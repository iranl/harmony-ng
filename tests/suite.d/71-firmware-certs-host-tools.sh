# Host tools: harmony_firmware.py SSL certificate check, fallback, and install
[ -n "${SCRIPT_DIR:-}" ] || SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
python3 "$SCRIPT_DIR/test_harmony_firmware_certs.py"
