# Host tools: decisions of #220 (migration ids and repeats, SSH host keys)

# tools/migrate_hub_configs.py: stock IR commands get no "repeats", devices keep PressMinRepeats
python3 "$SCRIPT_DIR/test_migrate_stock_repeats.py"
# tools/migrate_hub_configs.py: stock transports, power, inputs, maps and PressMinRepeats
python3 "$SCRIPT_DIR/test_migrate_stock_config.py"
# tools/migrate_hub_configs.py: long device ids get short ones, every reference follows
python3 "$SCRIPT_DIR/test_migrate_device_ids.py"
# tools/migrate_hub_configs.py: stock devices, power, inputs and remote maps from roles and ButtonMaps
python3 "$SCRIPT_DIR/test_migrate_stock_config.py"
# tools/migrate_hub_configs.py: two remotes of one Hub keep their own maps, a Companion its activity keys
python3 "$SCRIPT_DIR/test_migrate_companion_maps.py"
# tools/migrate_hub_configs.py: stock devices of more than one transport become Combined devices
python3 "$SCRIPT_DIR/test_migrate_multi_transport.py"
# tools/migrate_hub_configs.py: the stock time zone (Context.json) goes into settings.json
python3 "$SCRIPT_DIR/test_migrate_stock_timezone.py"
# Host tools check SSH host keys: accept-new, project known_hosts, --reset-host-key (fake ssh)
python3 "$SCRIPT_DIR/test_ssh_host_keys.py"
# build/check_fallback_modules.py: the modules of the previous root file system load in a new kernel
python3 "$SCRIPT_DIR/test_check_fallback_modules.py"
