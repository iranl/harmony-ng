# tools/harmony_hid.py on Linux without a hidraw node: the usbfs transport, its errors and the
# message the tools print (issue #241; fake sysfs and ioctl, no USB device)
python3 "$SCRIPT_DIR/test_hid_usbfs.py"
# tools/udev/60-harmony.rules: the rule harmony_hid.py prints and the docs show, in both bundles
python3 "$SCRIPT_DIR/test_udev_rule.py"
