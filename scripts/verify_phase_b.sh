#!/bin/bash
cd /mnt/c/Users/pavan/AppData/Local/Temp/opencode/idr-review-main

echo "=== Counting test results ==="
PASS_COUNT=$(grep -c '^PASS:' /tmp/final_test.log)
FAIL_COUNT=$(grep -c '^FAIL:' /tmp/final_test.log)
echo "PASS: $PASS_COUNT"
echo "FAIL: $FAIL_COUNT"
echo
echo "doc constants test output:"
grep -A7 'doc constants test' /tmp/final_test.log | head -8
