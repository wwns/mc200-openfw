#!/bin/sh

SP=""
[ -d /sp_rom/openfw ] && SP="/sp_rom"

mkdir -p /tmp/usr_def_audio /tmp/sd /tmp/etc
grep -q " /tmp/usr_def_audio " /proc/mounts 2>/dev/null || mount -t jffs2 /dev/mtdblock8 /tmp/usr_def_audio 2>/dev/null

insmod $SP/lib/modules/3.10.14/mmc_core.ko 2>/dev/null
insmod $SP/lib/modules/3.10.14/mmc_block.ko 2>/dev/null
insmod $SP/lib/modules/3.10.14/jzmmc_v12.ko 2>/dev/null
for i in 1 2 3 4 5 6; do
    grep -q "mmcblk0" /proc/partitions 2>/dev/null && break
    sleep 1
done
[ -e /dev/mmcblk0 ]   || mknod /dev/mmcblk0 b 179 0
[ -e /dev/mmcblk0p1 ] || mknod /dev/mmcblk0p1 b 179 1
mount /dev/mmcblk0p1 /tmp/sd 2>/dev/null || mount /dev/mmcblk0 /tmp/sd 2>/dev/null
grep -q " /tmp/sd " /proc/mounts 2>/dev/null && mkdir -p /tmp/sd/rec 2>/dev/null

if [ -f /tmp/sd/openfw_mtd7.squashfs ]; then
    if $SP/openfw/openfw_flash /dev/mtd7 /tmp/sd/openfw_mtd7.squashfs > /tmp/sd/openfw_flash.log 2>&1; then
        mv -f /tmp/sd/openfw_mtd7.squashfs /tmp/sd/openfw_mtd7.squashfs.done
        sync
        reboot -f
    else
        mv -f /tmp/sd/openfw_mtd7.squashfs /tmp/sd/openfw_mtd7.squashfs.failed
    fi
fi

[ -e /tmp/sd/openfw.conf ] || cp -f /tmp/usr_def_audio/openfw.conf /tmp/sd/openfw.conf 2>/dev/null
[ -e /tmp/sd/wpa.conf ] || cp -f /tmp/usr_def_audio/wpa.conf /tmp/sd/wpa.conf 2>/dev/null

cp -a /etc/* /tmp/etc/ 2>/dev/null
cat > /tmp/etc/banner << 'EOF'
   ___                    _______        __
  / _ \ _ __   ___ _ __  |  ___\ \      / /
 | | | | '_ \ / _ \ '_ \ | |_   \ \ /\ / /
 | |_| | |_) |  __/ | | ||  _|   \ V  V /
  \___/| .__/ \___|_| |_||_|      \_/\_/
       |_|   Mercusys MC200 (T23N + WQ9001)
-------------------------------------------------------------------------------
  OpenFW Local Edition  |  http://<CAM_IP>/  |  rtsp://<CAM_IP>/ch0
  Rescue SoftAP (no Wi-Fi >35s): SSID MC200-OpenFW (WPA2: openfw1234) @ 192.168.4.1
-------------------------------------------------------------------------------
EOF

PASSLINE=""
[ -f /tmp/sd/root_passwd.line ] && PASSLINE="/tmp/sd/root_passwd.line"
[ -z "$PASSLINE" ] && [ -f /tmp/usr_def_audio/root_passwd.line ] && PASSLINE="/tmp/usr_def_audio/root_passwd.line"
if [ -n "$PASSLINE" ]; then
    grep -v "^root:" /tmp/etc/passwd > /tmp/etc/passwd.new
    cat "$PASSLINE" /tmp/etc/passwd.new > /tmp/etc/passwd
    rm -f /tmp/etc/passwd.new
else
    echo "root::0:0:root:/tmp:/bin/sh" > /tmp/etc/passwd
fi
rm -f /tmp/etc/shadow /tmp/etc/shadow-
grep -q "^/bin/sh$" /tmp/etc/shells 2>/dev/null || echo "/bin/sh" >> /tmp/etc/shells
mount -o bind /tmp/etc /etc

for p in 42 43 49; do
    [ -d "/sys/class/gpio/gpio$p" ] || echo "$p" > /sys/class/gpio/export 2>/dev/null
    echo out > "/sys/class/gpio/gpio$p/direction" 2>/dev/null
done
echo 1 > /sys/class/gpio/gpio43/value 2>/dev/null
echo 0 > /sys/class/gpio/gpio42/value 2>/dev/null
echo 0 > /sys/class/gpio/gpio49/value 2>/dev/null

[ -e /dev/mtdblock1 ] || mknod /dev/mtdblock1 b 31 1
[ -e /dev/mtd1 ]      || mknod /dev/mtd1 c 90 2
$SP/openfw/settime 1798396800 2>/dev/null
lsmod | grep -q "^kdms "     || insmod /lib/modules/3.10.14/kdms.ko
lsmod | grep -q "^gpio "     || insmod /lib/modules/3.10.14/gpio.ko
lsmod | grep -q "^hawk_usb " || insmod /lib/modules/3.10.14/hawk_usb.ko
sleep 2
ifconfig lo 127.0.0.1 up
[ -x "$SP/openfw/openfw_mac" ] && "$SP/openfw/openfw_mac" wlan0 > /tmp/openfw_mac.log 2>&1
ifconfig wlan0 up

killall wpa_supplicant 2>/dev/null
WPACFG=""
[ -s /tmp/sd/wpa.conf ] && WPACFG="/tmp/sd/wpa.conf"
[ -s /tmp/usr_def_audio/wpa.conf ] && WPACFG="/tmp/usr_def_audio/wpa.conf"
[ -n "$WPACFG" ] && /usr/sbin/wpa_supplicant -B -i wlan0 -c "$WPACFG"
sleep 5

NETCFG=""
[ -s /tmp/sd/net.conf ] && NETCFG="/tmp/sd/net.conf"
[ -s /tmp/usr_def_audio/net.conf ] && NETCFG="/tmp/usr_def_audio/net.conf"
DHCP=""
CAM_IP=""
[ -n "$NETCFG" ] && . "$NETCFG"
if [ "$DHCP" != "1" ] && [ -n "$CAM_IP" ]; then
    ifconfig wlan0 "$CAM_IP" netmask "${NETMASK:-255.255.255.0}" up
    [ -n "$GW_IP" ] && route add default gw "$GW_IP" 2>/dev/null
    printf "nameserver %s\nnameserver 1.1.1.1\nnameserver 8.8.8.8\n" "${GW_IP:-1.1.1.1}" > /tmp/etc/resolv.conf
else
    $SP/openfw/openfw_dhcp wlan0 > /tmp/openfw_dhcp.log 2>&1 &
fi
[ -x "$SP/openfw/softap_watchdog.sh" ] && "$SP/openfw/softap_watchdog.sh" > /tmp/softap_watchdog.log 2>&1 &

if [ ! -f /tmp/usr_def_audio/dropbear_ed25519_host_key ]; then
    $SP/openfw/dropbearmulti dropbearkey -t ed25519 -f /tmp/usr_def_audio/dropbear_ed25519_host_key
fi
$SP/openfw/dropbearmulti dropbear -B -r /tmp/usr_def_audio/dropbear_ed25519_host_key -p 22

rm -f /etc/sensor /tmp/base-files/cfg
mkdir -p /etc/sensor /tmp/base-files/cfg
cp -f $SP/etc/default_isp/sc2331-t23.bin /etc/sensor/sc2331-t23.bin
cp -f $SP/etc/default_isp/sc2331-t23.bin /tmp/base-files/cfg/sc2331-t23.bin
insmod $SP/lib/modules/3.10.14/tx-isp-t23.ko isp_clk=200000000 isp_clka=600000000 direct_mode=0 isp_memopt=1
insmod $SP/lib/modules/3.10.14/sinfo.ko
echo "cfginput:sc2331 0x30 2 1 cgu_cim 24000000 2 0x3107 0xcb 0x3108 0x5c" > /proc/jz/sinfo/info
echo 1 > /proc/jz/sinfo/info
insmod $SP/config/auto_detect_sensor/modules/sensor_sc2331_t23.ko
insmod $SP/lib/modules/3.10.14/audio.ko spk_gpio=63 spk_level=1
insmod $SP/lib/modules/3.10.14/spi_tmi8150b_ir_cut.ko
insmod $SP/lib/modules/3.10.14/spi_tmi8150b_motor.ko CONFIG_X_MOTOR_MAX_SPEED=440 CONFIG_X_MOTOR_DIRECTION=1 CONFIG_X_MOTOR_FORWARD_DIRECTION=-1 CONFIG_X_MOTOR_MODEL="24BYJ28_64" CONFIG_X_MOTOR_START_ANGLE=0 CONFIG_X_MOTOR_END_ANGLE=340 CONFIG_X_MOTOR_PHY_START_ANGLE=0 CONFIG_X_MOTOR_PHY_END_ANGLE=340 CONFIG_X_MOTOR_CONSTRUCT_MASTER_TEETH=1 CONFIG_X_MOTOR_CONSTRUCT_SLAVE_TEETH=1 CONFIG_X_MOTOR_ACC_AND_DEC_DISABLE=1 CONFIG_Y_MOTOR_MAX_SPEED=440 CONFIG_Y_MOTOR_DIRECTION=1 CONFIG_Y_MOTOR_FORWARD_DIRECTION=1 CONFIG_Y_MOTOR_MODEL="24BYJ28_64" CONFIG_Y_MOTOR_START_ANGLE=-15 CONFIG_Y_MOTOR_END_ANGLE=55 CONFIG_Y_MOTOR_PHY_START_ANGLE=-15 CONFIG_Y_MOTOR_PHY_END_ANGLE=55 CONFIG_Y_MOTOR_CONSTRUCT_MASTER_TEETH=1 CONFIG_Y_MOTOR_CONSTRUCT_SLAVE_TEETH=1 CONFIG_Y_MOTOR_ACC_AND_DEC_DISABLE=1
echo /sbin/mdev > /proc/sys/kernel/hotplug
/sbin/mdev -s
sleep 1
killall hotplug2 2>/dev/null

$SP/openfw/openfw_ircut 0
LD_LIBRARY_PATH=$SP/usr/lib $SP/openfw/openfw_rtsp -f 25 -b 3072 > /tmp/openfw_rtsp.log 2>&1 &
$SP/openfw/openfw_web -p 80 > /tmp/openfw_web.log 2>&1 &
$SP/openfw/openfw_r2 > /tmp/openfw_r2.log 2>&1 &
$SP/openfw/openfw_tunnel > /tmp/openfw_tunnel.log 2>&1 &
$SP/openfw/openfw_ptz init
$SP/openfw/openfw_ptz center
echo 0 > /sys/class/gpio/gpio43/value 2>/dev/null
echo 1 > /sys/class/gpio/gpio42/value 2>/dev/null
