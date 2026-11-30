#ifndef ICONS_H
#define ICONS_H

#include <stdint.h>

/* Draw the icon called `name` in a size x size square with its top left corner at (x, y).
 * Known names: "pong", "calculator". Any other name gets a generic icon: a square in `accent`
 * (0xRRGGBB) with the first letter of `label` on it. */
void icon_draw(const char *name, const char *label, int x, int y, int size, uint32_t accent);

#endif
