#!/bin/bash
set -euo pipefail
test -e /.dockerenv && test "$(ls /sys/class/net)" = lo || exit 1
mkdir -p /tmp/lab/{payload,tests/mock_hardware}
cd /tmp/lab
cp -r /source payload/
cp /tests/hub_harness.py tests/
cp /tests/mock_hardware/{mock_rf_router.py,mock_hardware.c} tests/mock_hardware/
node --version
gcc --version | head -1
extra=()
for file in payload/source/{rf_netpair,device_layouts,device_layouts_data,rf_btpair,rf_receiver}.c; do
    if [[ -f "$file" ]]; then extra+=("$file"); fi
done
gcc -O1 -include sys/stat.h -include time.h -Dmain=hub_rf_main -Ipayload/source -o hub-rf /sim/cosim/hub.c \
  payload/source/{rf_state,rf_spi,rf_keymap,rf_ota,rf_sync,rf_pairing,rf_config_push,rf_button_list,rf_push_queue,rf_help,rf_sleep,rf_step_state,rf_fix,rf_api,rf_main,remote_stock_icons,custom_icon_registry,icon_pack,timezone_db,sha256,ota_verify,tweetnacl,cJSON}.c "${extra[@]}" -lpthread -lm
python3 /sim/cosim/run.py
