#pragma once

/* generate a labwc themerc that matches the current GTK4 theme colors.
 * call this whenever the GTK theme changes and follow with `labwc -r`. */
void generate_labwc_theme(void);
