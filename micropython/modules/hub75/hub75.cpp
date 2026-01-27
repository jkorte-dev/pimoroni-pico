#include <cstdio>
#include "drivers/hub75/hub75.hpp"
#include "libraries/pico_graphics/pico_graphics.hpp"
#include "pico/multicore.h"

#include "micropython/modules/util.hpp"


using namespace pimoroni;

extern "C" {
#include "hub75.h"
#include "py/builtin.h"
#include "py/mpthread.h"

#include "py/runtime.h"
#include "py/binary.h"
#include "py/objstr.h"
#include "py/objarray.h"

#include "micropython/modules/pimoroni_i2c/pimoroni_i2c.h"

typedef struct _ModPicoGraphics_obj_t {
    mp_obj_base_t base;
    PicoGraphics *graphics;
    DisplayDriver *display;
    void *spritedata;
    void *buffer;
    _PimoroniI2C_obj_t *i2c;
    //mp_obj_t scanline_callback; // Not really feasible in MicroPython
} ModPicoGraphics_obj_t;

typedef struct _mp_obj_float_t {
    mp_obj_base_t base;
    mp_float_t value;
} mp_obj_float_t;

const mp_obj_float_t const_float_1 = {{&mp_type_float}, 1.0f};

/********** WS2812 **********/

/***** Variables Struct *****/
typedef struct _Hub75_obj_t {
    mp_obj_base_t base;
    Hub75* hub75;
    void *buf;
} _Hub75_obj_t;

_Hub75_obj_t *hub75_obj;


void __isr dma_complete() {
    if(hub75_obj) hub75_obj->hub75->dma_complete();
}

/***** Print *****/
void Hub75_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind; // Unused input parameter
    _Hub75_obj_t *self = MP_OBJ_TO_PTR2(self_in, _Hub75_obj_t);
    mp_print_str(print, "Hub75( ");

    mp_print_str(print, "dimensions = ");
    mp_obj_print_helper(print, mp_obj_new_int(self->hub75->width), PRINT_REPR);
    mp_print_str(print, " x ");
    mp_obj_print_helper(print, mp_obj_new_int(self->hub75->height), PRINT_REPR);

    switch(self->hub75->panel_type) {
        case PANEL_GENERIC:
            mp_print_str(print, ", panel: generic ");
            break;
        case PANEL_FM6126A:
            mp_print_str(print, ", panel: fm6126a ");
            break;
    }

    mp_print_str(print, " )");
}

/***** Destructor ******/
mp_obj_t Hub75___del__(mp_obj_t self_in) {
    _Hub75_obj_t *self = MP_OBJ_TO_PTR2(self_in, _Hub75_obj_t);
    self->hub75->stop(dma_complete);
    m_del_class(Hub75, self->hub75);
    return mp_const_none;
}

/***** Constructor *****/
mp_obj_t Hub75_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args) {
    enum { 
        ARG_width,
        ARG_height,
        ARG_buffer,
        ARG_panel_type,
        ARG_stb_invert,
        ARG_color_order
    };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_width, MP_ARG_REQUIRED | MP_ARG_INT },
        { MP_QSTR_height, MP_ARG_REQUIRED | MP_ARG_INT },
        { MP_QSTR_buffer, MP_ARG_OBJ, {.u_obj = nullptr} },
        { MP_QSTR_panel_type, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_stb_invert, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_color_order, MP_ARG_INT, {.u_int = (uint8_t)Hub75::COLOR_ORDER::RGB} },
    };

    // Parse args.
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    int width = args[ARG_width].u_int;
    int height = args[ARG_height].u_int;
    PanelType paneltype = (PanelType)args[ARG_panel_type].u_int;
    bool stb_invert = args[ARG_stb_invert].u_int;
    Hub75::COLOR_ORDER color_order = (Hub75::COLOR_ORDER)args[ARG_color_order].u_int;

    Pixel *buffer = nullptr;

    if (args[ARG_buffer].u_obj) {
        mp_buffer_info_t bufinfo;
        mp_get_buffer_raise(args[ARG_buffer].u_obj, &bufinfo, MP_BUFFER_RW);
        buffer = (Pixel *)bufinfo.buf;
        if(bufinfo.len < (size_t)(width * height * sizeof(Pixel))) {
            mp_raise_ValueError(MP_ERROR_TEXT("Supplied buffer is too small!"));
        }
    } else {
        buffer = m_new(Pixel, width * height);
    }

    hub75_obj = mp_obj_malloc_with_finaliser(_Hub75_obj_t, &Hub75_type);
    hub75_obj->buf = buffer;
    hub75_obj->hub75 = m_new_class(Hub75, width, height, buffer, paneltype, stb_invert, color_order);

    return MP_OBJ_FROM_PTR(hub75_obj);
}

mp_obj_t Hub75_clear(mp_obj_t self_in) {
    _Hub75_obj_t *self = MP_OBJ_TO_PTR2(self_in, _Hub75_obj_t);
    self->hub75->clear();
    return mp_const_none;
}

mp_obj_t Hub75_update(mp_obj_t self_in, mp_obj_t graphics_in) {
    _Hub75_obj_t *self = MP_OBJ_TO_PTR2(self_in, _Hub75_obj_t);
    ModPicoGraphics_obj_t *picographics = MP_OBJ_TO_PTR2(graphics_in, ModPicoGraphics_obj_t);

    self->hub75->update(picographics->graphics);

    return mp_const_none;
}


void convert_buffer(int num_values, uint8_t* rgb565_values, uint8_t* rgb888_values) {
    // Convert each RGB565 value to RGB888
    for (int i = 0; i < num_values; i++) {
        // Combine two bytes into a 16-bit value (little-endian)
        uint16_t rgb565 = (rgb565_values[i * 2 + 1] << 8) | rgb565_values[i * 2];
        // Store in output array (RGB triplets) order is bgr !
        rgb888_values[i * 4 + 2] = ((((rgb565 >> 11) & 0x1F) * 527) + 23) >> 6;
        rgb888_values[i * 4 + 1] = ((((rgb565 >> 5) & 0x3F) * 259) + 33) >> 6;
        rgb888_values[i * 4    ] = (((rgb565 & 0x1F) * 527) + 23) >> 6;
        rgb888_values[i * 4 + 3] = 0; // aligned as 4 bytes!
   }
}

mp_obj_t Hub75_blitb(mp_obj_t self_in, mp_obj_t object_in) {
    _Hub75_obj_t *self = MP_OBJ_TO_PTR2(self_in, _Hub75_obj_t);
    mp_buffer_info_t bufinfo;
    mp_get_buffer_raise(object_in, &bufinfo, MP_BUFFER_RW);
    //if (mp_obj_is_type(value, &mp_type_bytes)) {
    if (bufinfo.typecode != BYTEARRAY_TYPECODE) {
        mp_raise_ValueError(MP_ERROR_TEXT("expected a bytearray"));
    }

    int num_values = bufinfo.len / 2;  // 2 bytes per value
    
    // Output RGB888 array
    uint8_t rgb888_values[num_values * 4];
    
    convert_buffer(num_values, /*rgb565_values*/ (uint8_t *) bufinfo.buf, rgb888_values);
    void * data = rgb888_values;

    uint width = self->hub75->width;
    uint height = self->hub75->height;
    size_t buf_size = width * height * 4; // 4! bytes rgb888 buffer
    if ((bufinfo.len / 2) * 4 < buf_size) {
        mp_raise_ValueError(MP_ERROR_TEXT("bytearray too small")); // jk 
    }
    self->hub75->copy_to_back_buffer(data, buf_size, 0, 0, width, height); // data , size, xstart, ystart, int g_width, int g_height
  
    return mp_const_none;
}

mp_obj_t Hub75_blit(mp_obj_t self_in, mp_obj_t object_in) {
    _Hub75_obj_t *self = MP_OBJ_TO_PTR2(self_in, _Hub75_obj_t);
    mp_buffer_info_t bufinfo;
    mp_get_buffer_raise(object_in, &bufinfo, MP_BUFFER_RW);
    //if (mp_obj_is_type(value, &mp_type_bytes)) {
    if (bufinfo.typecode != BYTEARRAY_TYPECODE) {
        mp_raise_ValueError(MP_ERROR_TEXT("expected a bytearray"));
    }

    //uint8_t *data = bufinfo.buf; // 

    uint width = self->hub75->width;
    uint height = self->hub75->height;
    size_t buf_size = width * height * 3; // 3 actually 4! bytes rgb888 buffer
    if (bufinfo.len < buf_size) {
        mp_raise_ValueError(MP_ERROR_TEXT("bytearray too small")); // jk 
    }
    self->hub75->copy_to_back_buffer(bufinfo.buf, buf_size, 0, 0, width, height); // data , size, xstart, ystart, int g_width, int g_height
  
    return mp_const_none;
}

mp_obj_t Hub75_start(mp_obj_t self_in) {
    _Hub75_obj_t *self = MP_OBJ_TO_PTR2(self_in, _Hub75_obj_t);
    self->hub75->start(dma_complete);
    return mp_const_none;
}

mp_obj_t Hub75_stop(mp_obj_t self_in) {
    _Hub75_obj_t *self = MP_OBJ_TO_PTR2(self_in, _Hub75_obj_t);
    self->hub75->stop(dma_complete);
    return mp_const_none;
}

mp_obj_t Hub75_set_pixel(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_r, ARG_g, ARG_b };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ },
        { MP_QSTR_x, MP_ARG_REQUIRED | MP_ARG_INT },
        { MP_QSTR_y, MP_ARG_REQUIRED | MP_ARG_INT },
        { MP_QSTR_r, MP_ARG_REQUIRED | MP_ARG_INT },
        { MP_QSTR_g, MP_ARG_REQUIRED | MP_ARG_INT },
        { MP_QSTR_b, MP_ARG_REQUIRED | MP_ARG_INT }
    };

    // Parse args.
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    int x = args[ARG_x].u_int;
    int y = args[ARG_y].u_int;
    int r = args[ARG_r].u_int;
    int g = args[ARG_g].u_int;
    int b = args[ARG_b].u_int;

    _Hub75_obj_t *self = MP_OBJ_TO_PTR2(args[ARG_self].u_obj, _Hub75_obj_t);
    self->hub75->set_pixel(x, y, r, g, b);

    return mp_const_none;
}

}