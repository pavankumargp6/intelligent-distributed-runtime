#!/bin/bash
cd /mnt/c/Users/pavan/AppData/Local/Temp/opencode/idr-review/phase3-phase/tests
for f in *.sh; do
    # Fix client_submit build lines
    sed -i 's/tests\/client_submit.c src\/network_protocol.c/tests\/client_submit.c src\/log.c src\/network_protocol.c/g' "$f"
    # Fix client_status build lines
    sed -i 's/tests\/client_status.c src\/network_protocol.c/tests\/client_status.c src\/log.c src\/network_protocol.c/g' "$f"
    # Fix client_query build lines
    sed -i 's/tests\/client_query.c src\/network_protocol.c/tests\/client_query.c src\/log.c src\/network_protocol.c/g' "$f"
    # Fix client_persistent_submit build lines (if any)
    sed -i 's/tests\/client_persistent_submit.c src\/network_protocol.c/tests\/client_persistent_submit.c src\/log.c src\/network_protocol.c/g' "$f"
done
echo "Done fixing client build lines"