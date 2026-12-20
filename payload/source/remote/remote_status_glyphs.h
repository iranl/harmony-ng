/* Status symbols drawn on the native pixel grid. Each character is one
 * pixel at 0, 25, 50, 75 or 100 percent coverage (" .+*#"). Tint these
 * with the current palette, including Classic, without PNG or font work. */
#ifndef HARMONY_REMOTE_STATUS_GLYPHS_H
#define HARMONY_REMOTE_STATUS_GLYPHS_H

static const char status_lost[] =
    "+*          +++"
    "*#*.        ###"
    " *##.       ###"
    "  +##.  +++ ###"
    "   +##+ +## ###"
    "    .##* .# ###"
    "     .##* . ###"
    "    *. *#*. *##"
    "    ##. *##. *#"
    "+++ ###  +##. +"
    "### ### + +##+ "
    "### ### #* .##+"
    "+++ +++ ++. .#+";

static const char status_silent[] =
    "            .* "
    "            *#."
    "            *#+"
    "       +#*  *#+"
    "       *##. *#+"
    "       *##. *#+"
    "    **.*##. *#+"
    "   .##+*##. *#."
    "   .##+*##. .+ "
    "++..##+*##.    "
    "##*.##+*##. *#."
    "##*.##+*##. ##+"
    "++. ++ .++  .+ ";

static const char status_usb[] =
    "        .      "
    "      +*#*     "
    "     *####     "
    "    +#++#+ .   "
    " ++.#*     **  "
    "*####......*#* "
    "##############*"
    "*##*.##....*#* "
    " ++  .#+   **  "
    "      +#.*##.  "
    "       *####.  "
    "        .*##.  "
    "          ..   ";

static const char status_timer[] =
    "     *###*     "
    "     .+*+.     "
    "    +#####+ ** "
    "   *#*+.+*###. "
    "  .#+  *  +#+  "
    "  **  .#.  **  "
    "  #+  .#.  +#  "
    " .#+  .#*. +#. "
    "  #+   .#* +#  "
    "  *#     . #*  "
    "  .#*     *#.  "
    "   .##*+*##.   "
    "    .*###*.    ";

static const char status_update[] =
    "      .#.      "
    "      +#+      "
    "      +#+      "
    "   .. +#+ ..   "
    "   ##.+#+.##   "
    "   +##*#*##+   "
    "    +#####+    "
    "     +###+     "
    "**    +#+    **"
    "##           ##"
    "##           ##"
    "*#############*"
    ".#############.";

static const char status_battery[] =
    " *###############*   "
    "**...............**  "
    "#.               .#  "
    "#.               .# +"
    "#.               .#.#"
    "#.               .#.#"
    "#.               .#.#"
    "#.               .# +"
    "#.               .#  "
    "**...............**  "
    " *###############*   ";

#endif
