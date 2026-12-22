# build/deploy_hub.py: the web UI sent in one transfer, unpacked into a stage folder, checked and
# moved into place pages last; the file by file upload when the Hub cannot take it (the Hub's side
# runs in a local sh, no Hub)
python3 "$SCRIPT_DIR/test_deploy_hub_webui_archive.py"
