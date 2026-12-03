#include "ui_palette.h"

#include <inttypes.h>
#include <stdio.h>

uint32_t ui_palette_rgb(enum Colors id)
{
    /* theme_colors holds 0xAARRGGBB; recolor markup and lv_color_hex() take
     * the low 24 bits. */
    return theme_colors[active_theme_index][id] & 0x00FFFFFFU;
}

lv_color_t ui_palette_color(enum Colors id)
{
    return lv_color_hex(ui_palette_rgb(id));
}

char *ui_palette_markup(enum Colors id, char out[UI_PALETTE_MARKUP_SIZE])
{
    snprintf(out, UI_PALETTE_MARKUP_SIZE, "#%06" PRIX32 " ", ui_palette_rgb(id));
    return out;
}
