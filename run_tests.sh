#!/bin/bash

set -euo pipefail
cd "$(dirname "$0")"

if [ "$(id -u)" -ne 0 ]; then
    echo "Please run with sudo"
    exit 1
fi
if [ ! -f sbpipe.ko ]; then
    echo "Missing sbpipe.ko"
    exit 1
fi

for test in basic blocking nonblock poll stress; do
    if [ ! -x "tests/test_$test" ]; then
        echo "Missing tests/test_$test"
        exit 1
    fi
done
if [ -d /sys/module/sbpipe ]; then
    rmmod sbpipe
fi

cleanup() {
    if [ -d /sys/module/sbpipe ]; then
        rmmod sbpipe
    fi
}

trap cleanup EXIT
marker="sbpipe-test-start-$$"
echo "$marker" > /dev/kmsg
echo "=== Module initialization ==="

insmod sbpipe.ko
udevadm settle

if [ ! -c /dev/sbpipe0 ] || [ ! -c /dev/sbpipe1 ]; then
    echo "Device creation: FAIL"
    exit 1
fi

echo "Device creation: PASS"

if [ "$(cat /sys/module/sbpipe/parameters/capacity)" != "4096" ]; then
    echo "Default capacity: FAIL"
    exit 1
fi

echo "Default capacity: PASS"
rmmod sbpipe
udevadm settle

if [ -e /dev/sbpipe0 ] || [ -e /dev/sbpipe1 ]; then
    echo "Device removal: FAIL"
    exit 1
fi

echo "Device removal: PASS"

insmod sbpipe.ko capacity=128
udevadm settle

if [ "$(cat /sys/module/sbpipe/parameters/capacity)" != "128" ]; then
    echo "Custom capacity: FAIL"
    exit 1
fi

echo "Custom capacity: PASS"
for test in basic blocking nonblock poll stress; do
    echo
    echo "=== Test $test ==="

    if timeout 120 "./tests/test_$test"; then
        echo "Test $test: PASS"
    else
        echo "Test $test: FAIL"
        exit 1
    fi
done
echo
echo "=== Module in use ==="

exec 3</dev/sbpipe0

if rmmod sbpipe; then
    exec 3<&-
    echo "Module protection: FAIL"
    exit 1
fi

exec 3<&-

echo "Module protection: PASS"
echo
echo "=== Module cleanup ==="

rmmod sbpipe
udevadm settle

if [ -d /sys/module/sbpipe ] ||
   [ -e /dev/sbpipe0 ] ||
   [ -e /dev/sbpipe1 ]; then
    echo "Module cleanup: FAIL"
    exit 1
fi

echo "Module cleanup: PASS"
echo
echo "=== Kernel log check ==="

dmesg | awk -v m="$marker" '
    index($0, m) { found=1; next }
    found { print }
    END { if (!found) exit 1 }
' > dmesg-test.log

if grep -Ei 'BUG:|WARNING:|Oops:|kernel panic' dmesg-test.log; then
    echo "Kernel log: FAIL"
    exit 1
fi

echo "Kernel log: PASS"

echo
echo "=== ALL TESTS PASSED ==="
exit 0