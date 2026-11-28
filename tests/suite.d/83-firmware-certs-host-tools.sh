# tools/harmony_firmware.py: every SSL context handed to urlopen keeps the certificate and host name
# checks, the retry after a certificate error and its CA sources (urlopen replaced, no network)
python3 "$SCRIPT_DIR/test_harmony_firmware_certs.py"
