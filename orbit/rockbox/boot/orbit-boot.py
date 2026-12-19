#!/usr/bin/env python3
"""Make a Rockbox source tree boot straight into ORBIT's look: its power-on
logo becomes ORBIT's splash (the same picture ORBIT shows while it opens),
full screen on black, without the version line under it.

    python3 orbit-boot.py /path/to/rockbox

Works on Rockbox 3.15, 4.0 and the current development tree. It changes two
things, for 176x132 colour screens (the iPod nano 1G and 2G) only:

  apps/bitmaps/native/SOURCES   the logo is rockboxlogo.176x132x16.bmp
                                (copied in from here; made by tools/mkboot.c)
  apps/main.c (4.0, dev) or     show_logo_boot() / show_logo() draws just that
  apps/misc.c (3.15)

Running it again changes nothing more. Then build as usual (make, make zip);
ORBIT itself goes in with add-to-rockbox.sh, and Settings > Open at power-on
inside ORBIT makes Rockbox start it."""
import os, shutil, sys

here = os.path.dirname(os.path.abspath(__file__))
LOGO = "rockboxlogo.176x132x16.bmp"
MARK = "ORBIT_BOOT_LOGO"


def patch(path, old, new):
    s = open(path, encoding="utf-8").read()
    if MARK in s or LOGO in s:
        return "already"
    if s.count(old) != 1:
        sys.exit("%s: don't know this version (%d matches)" % (path, s.count(old)))
    open(path, "w", encoding="utf-8").write(s.replace(old, new))
    return "patched"


def main(tree):
    native = os.path.join(tree, "apps", "bitmaps", "native")
    shutil.copy(os.path.join(here, LOGO), os.path.join(native, LOGO))
    print("SOURCES:", patch(os.path.join(native, "SOURCES"),
          "#elif (LCD_WIDTH == 176) && (LCD_DEPTH >= 16)\nrockboxlogo.176x54x16.bmp\n",
          "#elif (LCD_WIDTH == 176) && (LCD_HEIGHT == 132) && (LCD_DEPTH >= 16)\n" + LOGO + "\n"
          "#elif (LCD_WIDTH == 176) && (LCD_DEPTH >= 16)\nrockboxlogo.176x54x16.bmp\n"))

    block = """
#if (LCD_WIDTH == 176) && (LCD_HEIGHT == 132) && (LCD_DEPTH >= 16)
#define ORBIT_BOOT_LOGO
#endif
"""
    draw = """
#ifdef ORBIT_BOOT_LOGO
    {   /* ORBIT's build: its splash, the whole screen, on black */
        unsigned bg = lcd_get_background();
        lcd_set_background(LCD_BLACK);
        lcd_clear_display();
        lcd_set_background(bg);
        lcd_bmp(&bm_rockboxlogo, (LCD_WIDTH - BMPWIDTH_rockboxlogo) / 2,
                (LCD_HEIGHT - BMPHEIGHT_rockboxlogo) / 2);
        lcd_update();
#ifdef SIMULATOR
        sleep(HZ);
#endif
        return 0;
    }
#endif
"""
    main_c = os.path.join(tree, "apps", "main.c")
    if "int show_logo_boot( void )\n{" in open(main_c, encoding="utf-8").read():
        print("main.c:", patch(main_c, "int show_logo_boot( void )\n{\n",
                               block + "int show_logo_boot( void )\n{" + draw))
    else:
        misc_c = os.path.join(tree, "apps", "misc.c")
        print("misc.c:", patch(misc_c, "int show_logo( void )\n{\n", block + "int show_logo( void )\n{" + draw))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
