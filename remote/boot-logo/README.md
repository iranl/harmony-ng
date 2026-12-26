# Remote boot logo

The Harmony-NG logo for the start-up screen of the touchscreen remotes. Every remote Harmony-NG supports (Elite, Ultimate, Ultimate One, Ultimate Home, 950, Touch) has the same 240 x 320 portrait screen (`FB_WIDTH`/`FB_HEIGHT` in `payload/source/remote/remote_state.h`), so one image fits all of them.

Two designs, each 240 x 320 on black:

| Design | Content |
|---|---|
| `harmony-ng-boot-wordmark` | the white "harmony·ng" wordmark with the orange dot, 200 px wide, centred |
| `harmony-ng-boot-mark` | the square "h·ng" mark, 150 px wide, centred |

Each in three formats:

| File | Format | For |
|---|---|---|
| `*.png` | PNG, RGB | preview, or drawing from user space |
| `*.rgb565` | raw framebuffer, RGB565 little-endian, 153,600 bytes | written as it is to `/dev/fb0` (e.g. `cat harmony-ng-boot-wordmark.rgb565 > /dev/fb0`) |
| `*_clut224.ppm` | plain PPM (P3), 224 colours | the Linux kernel boot logo: the input of the kernel's `scripts/pnmtologo` (`CONFIG_LOGO`, a `logo_*_clut224.ppm` in `drivers/video/logo/`) |

## Where the stock logo comes from

The stock U-Boot 2010.12 draws it: it sets the ILI9340 up over bit-banged 3-wire SPI (GPIOs 97-100) and writes the Logitech logo from a run-length table; the stock kernel and start-up scripts draw nothing over it. Replacing that logo means rewriting the bootloader area of the NAND, the one flash write that can brick a remote. Instead:

- U-Boot-NG (`build/build_uboot_ng.sh`, `BOARDS=remote`), which the stock U-Boot starts from the UBI `kernel` volume, draws the wordmark over the stock logo, from the run-length table that `build/uboot_ng/remote_logo.py` makes of `harmony-ng-boot-wordmark.rgb565` (checked by `tests/test_uboot_ng_remote_logo.py`). While it waits for fastboot it adds an orange band along the bottom.
- Without U-Boot-NG, writing the `.rgb565` image at the start of the boot script replaces the stock logo shortly after power-on.

## Source

Made from the Harmony-NG brand icons of the Home Assistant integration (`custom_components/harmony_ng/brand/` in `Harmony-NG/ha-harmony-ng`, the dark variants), scaled and centred with Pillow.
