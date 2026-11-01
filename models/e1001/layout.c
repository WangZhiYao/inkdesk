#include "layout.h"

const font_t *layout_font_clock(void)
{
    return font_get(62);
}

const font_t *layout_font_display(void)
{
    return font_get(26);
}

const font_t *layout_font_title(void)
{
    return font_get(16);
}

const font_t *layout_font_body(void)
{
    return font_get(14);
}
