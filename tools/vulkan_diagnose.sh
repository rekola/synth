#!/bin/bash
# Finds which part of a Vulkan frame loses the device: runs synth for a few seconds with each part drawn the older way.
# Usage: tools/vulkan_diagnose.sh [path to synth]. Save your work first: a lost device can disturb the desktop.
synth=${1:-build/synth}
log=$(mktemp)
began=$(date '+%Y-%m-%d %H:%M:%S')
for old in all uploads compare bloom nobloom cull output none; do
  CELLUI_VULKAN_OLD=$old timeout -k 5 "${SECONDS_EACH:-8}" "$synth" --null-audio --ui vulkan >"$log" 2>&1
  code=$?
  [ "$old" = all ] && grep "cellui Vulkan" "$log"
  if grep -q "VkResult" "$log"; then result="FAILED  $(grep -m1 VkResult "$log")"
  elif [ $code = 124 ] || [ $code = 0 ]; then result="drew"
  else result="ended with $code: $(tail -n1 "$log")"; fi
  printf '%-8s %s\n' "$old" "$result"
  sleep 2
done
rm -f "$log"
echo "--- kernel log"
journalctl _TRANSPORT=kernel --since "$began" --no-pager 2>/dev/null | grep -iE "amdgpu|nvrm|xid|i915|xe |gpu|drm" | tail -n 40
