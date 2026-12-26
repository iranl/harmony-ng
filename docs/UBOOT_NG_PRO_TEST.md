# Testing U-Boot-NG on a Harmony Pro 2400 (network fastboot)

U-Boot-NG is the recovery boot loader of Harmony-NG: a Hub that no longer starts can be repaired with
`fastboot`, without a serial cable. On the regular Hub fastboot runs over USB. The Pro 2400's micro-USB
carries power only, so on the Pro it runs over Ethernet: U-Boot-NG gets an address from your router (DHCP)
and listens for fastboot on UDP port 5554. One image, `u-boot-ng-hub.uImage`, serves both models: it reads
the factory skin number (115 on the Pro) and picks USB or network by it.

This test runs U-Boot-NG **from RAM only**. Nothing is written to the flash, and the next power cycle
starts the Pro exactly as before.

## What you need

- A Pro 2400 with its serial console connected (3.3 V USB-serial adapter, 115200 8N1), as in
  [OFFLINE_UNBRICK_AND_ROOT_GUIDE.md](OFFLINE_UNBRICK_AND_ROOT_GUIDE.md).
- The Pro on your network by Ethernet, with a DHCP server (your router).
- A TFTP server on your computer with `u-boot-ng-hub.uImage` in its folder (from the release bundle's
  `kernel6/` folder, or the file you were sent), and UDP port 69 allowed through the firewall.
- `fastboot` from the Android SDK Platform-Tools (any recent version; it speaks UDP with `-s udp:ADDRESS`).

## Steps

1. **Stop the stock boot loader:** run `python tools/uboot_catch.py <port>`, plug the Pro in, close the tool
   at the `ar7240>` prompt and open a serial terminal on the same port. **Keep a log of everything the
   terminal shows from here on**: it is what we need back.
2. **Load U-Boot-NG into RAM and start it** (both addresses filled in, as in the unbrick guide):

   ```text
   setenv ipaddr <a free address on your network>
   setenv serverip <your computer's address>
   setenv ethact eth1
   tftpboot 0x81000000 u-boot-ng-hub.uImage
   bootm 0x81000000
   ```

3. **What should appear:**
   - `U-Boot 2026.10 ...`, then `Pair:  released` and a `Boot:` line.
   - `Bad Magic Number` or a similar kernel error, then `Fastboot: kernel`. This is expected: the Pro's
     flash still has the old layout, so U-Boot-NG finds no kernel where it looks and goes to fastboot.
   - `BOOTP broadcast 1` ..., then `DHCP client bound to address A.B.C.D`.
   - `Using eth... device` and `Listening for fastboot command on A.B.C.D`.

   If DHCP gets no answer, U-Boot-NG asks again, about every 30 s, until it does. Note in your report how long
   it took. Also try it once with the Ethernet cable unplugged at the start and plugged in a minute later.
4. **Talk to it from your computer** (A.B.C.D from the `Listening` line):

   ```text
   fastboot -s udp:A.B.C.D getvar version-bootloader
   fastboot -s udp:A.B.C.D oem run:printenv hubskin hubnet ethaddr ethact
   fastboot -s udp:A.B.C.D stage <any file of a few MB>
   ```

   - The first line answers `version-bootloader: U-Boot 2026.10`.
   - The second answers `OKAY`. Its output shows on the serial terminal: `hubskin=115`, `hubnet=1`, the
     Pro's MAC address and the Ethernet device in use.
   - The third reports a transfer speed: note it.
5. **Finish:** `fastboot -s udp:A.B.C.D reboot`. The Pro restarts with its own system, unchanged.

**Do not run `fastboot flash`** in this test. The partitions U-Boot-NG names are those of the new flash
layout, and on a Pro that has not been converted, they overwrite its kernel.

## What to send back

- The serial log from step 1 to the end.
- The output of the `fastboot` commands.
- Whether the Pro started normally after step 5.
- Which Ethernet port and switch you used, if the Pro was not plugged straight into the router.
