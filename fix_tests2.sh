#!/bin/bash
cd /mnt/c/Users/pavan/AppData/Local/Temp/opencode/idr-review/phase3-phase/tests
for f in *.sh; do
    sed -i 's/src\/auth.c src\/auth_config.c \\/src\/auth.c src\/auth_config.c src\/policy.c \\/g' "$f"
done