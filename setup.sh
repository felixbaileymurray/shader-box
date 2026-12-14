#!/bin/sh
# Run on the Pi from this folder: sudo sh setup.sh
set -e
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
apt-get update
apt-get install -y --no-install-recommends build-essential pkg-config \
  libdrm-dev libgbm-dev libegl-dev libgles-dev libasound2-dev alsa-utils
make
make install
install -m 644 shaderbox.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable shaderbox

BOOT=/boot/firmware; [ -d $BOOT ] || BOOT=/boot
grep -q '^dtoverlay=vc4-kms-v3d' $BOOT/config.txt || echo 'dtoverlay=vc4-kms-v3d' >> $BOOT/config.txt
grep -q 'vt.global_cursor_default=0' $BOOT/cmdline.txt || sed -i 's/$/ vt.global_cursor_default=0 consoleblank=0/' $BOOT/cmdline.txt

# trim background work on the single-core Zero
for s in apt-daily.timer apt-daily-upgrade.timer man-db.timer e2scrub_all.timer bluetooth.service hciuart.service triggerhappy.service ModemManager.service; do
  systemctl disable --now $s 2>/dev/null || true
done

if [ "$1" = "--host-usb" ]; then
  # switch the USB port from Mac-cable (gadget) mode to host mode for the MIDI hub
  # turn off rpi-usb-gadget without dropping this SSH session; takes effect on reboot
  systemctl disable rpi-usb-gadget-ics.service rpi-usb-gadget.service 2>/dev/null || true
  rm -f /etc/modules-load.d/usb-gadget.conf
  sed -i 's/ modules-load=dwc2,g_ether//' $BOOT/cmdline.txt
  sed -i '/^dtoverlay=dwc2/d' $BOOT/config.txt
  printf '\n[all]\ndtoverlay=dwc2,dr_mode=host\n' >> $BOOT/config.txt
  echo "USB set to host mode. Reboot, then connect via the hub's network dongle."
fi
echo "Done. Reboot to start shaderbox: sudo reboot"
