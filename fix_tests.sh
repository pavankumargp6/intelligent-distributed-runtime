#!/bin/bash
cd /mnt/c/Users/pavan/AppData/Local/Temp/opencode/idr-review/phase3-phase/tests
for f in *.sh; do
    sed -i 's/auth.c auth_config.c/auth.c auth_config.c policy.c/g' "$f"
done