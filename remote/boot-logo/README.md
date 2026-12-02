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

From the stock Ultimate firmware (4.15.330; the Elite is the same platform): the stock start-up scripts draw nothing, while the stock U-Boot sets up the LCD itself and the stock kernel has the framebuffer boot logo (`fb_show_logo`). Which of the two draws the Logitech logo is not confirmed yet. A kernel built by us can carry the `_clut224.ppm` logo; replacing a logo drawn by the bootloader would mean rewriting the bootloader partition, the one flash write that can brick a remote. On today's remotes, writing the `.rgb565` image at the start of the boot script replaces the stock logo shortly after power-on without touching either.

## Source

Made from the Harmony-NG brand icons of the Home Assistant integration (`custom_components/harmony_ng/brand/` in `alexdelprete/ha-harmony-ng`, the dark variants), scaled and centred with Pillow.
