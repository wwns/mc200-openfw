#!/bin/sh
CAM_IP="192.168.1.100"
NETMASK="255.255.255.0"
GW_IP="192.168.1.1"

grep -q " /proc " /proc/mounts 2>/dev/null || mount -t proc proc /proc
grep -q " /sys " /proc/mounts 2>/dev/null  || mount -t sysfs sysfs /sys
grep -q " /tmp " /proc/mounts 2>/dev/null  || mount -t tmpfs tmpfs /tmp

# LED init: GPIO 43 = Red, GPIO 42 = Green, GPIO 49 = IR LED (active_low=0)
for p in 42 43 49; do
    [ -d "/sys/class/gpio/gpio$p" ] || echo "$p" > /sys/class/gpio/export 2>/dev/null
    echo out > "/sys/class/gpio/gpio$p/direction" 2>/dev/null
done
echo 1 > /sys/class/gpio/gpio43/value 2>/dev/null
echo 0 > /sys/class/gpio/gpio42/value 2>/dev/null
echo 1 > /sys/class/gpio/gpio49/value 2>/dev/null

[ -e /dev/watchdog ] || mknod /dev/watchdog c 10 130
printf "V" > /dev/watchdog 2>/dev/null

mkdir -p /dev/pts /dev/shm /var/run/wpa_supplicant /tmp/etc /etc/sensor /tmp/base-files/cfg
grep -q " /dev/pts " /proc/mounts 2>/dev/null || mount -t devpts devpts /dev/pts
grep -q " /dev/shm " /proc/mounts 2>/dev/null || mount -t tmpfs tmpfs /dev/shm
[ -e /dev/null ]    || mknod /dev/null c 1 3
[ -e /dev/ptmx ]    || mknod /dev/ptmx c 5 2
[ -e /dev/tty ]     || mknod /dev/tty c 5 0
[ -e /dev/random ]  || mknod /dev/random c 1 8
[ -e /dev/urandom ] || mknod /dev/urandom c 1 9

if ! grep -q " /etc " /proc/mounts 2>/dev/null; then
    cp -a /etc/* /tmp/etc/ 2>/dev/null
    if [ -f /tmp/sd/root_passwd.line ]; then
        grep -v "^root:" /tmp/etc/passwd > /tmp/etc/passwd.new
        cat /tmp/sd/root_passwd.line /tmp/etc/passwd.new > /tmp/etc/passwd
        rm -f /tmp/etc/passwd.new
    else
        echo "root::0:0:root:/tmp:/bin/sh" > /tmp/etc/passwd
    fi
    rm -f /tmp/etc/shadow
    grep -q "^/bin/sh$" /tmp/etc/shells 2>/dev/null || echo "/bin/sh" >> /tmp/etc/shells
    mount -o bind /tmp/etc /etc
fi

[ -x /tmp/sd/settime ] && /tmp/sd/settime 1797978500

echo "[1/5] Ladowanie sterownikow Wi-Fi WQ9001..."
lsmod | grep -q "^kdms "     || insmod /lib/modules/3.10.14/kdms.ko
lsmod | grep -q "^gpio "     || insmod /lib/modules/3.10.14/gpio.ko
lsmod | grep -q "^hawk_usb " || insmod /lib/modules/3.10.14/hawk_usb.ko
sleep 2
ifconfig wlan0 up

echo "[2/5] Laczenie z Wi-Fi..."
killall wpa_supplicant 2>/dev/null
/usr/sbin/wpa_supplicant -B -i wlan0 -c /tmp/sd/wpa.conf
sleep 5
ifconfig wlan0 "$CAM_IP" netmask "$NETMASK" up
route add default gw "$GW_IP" 2>/dev/null

echo "[3/5] Start Dropbear SSH (port 22)..."
killall dropbearmulti 2>/dev/null
if [ ! -f /tmp/sd/dropbear_ed25519_host_key ]; then
    /tmp/sd/dropbearmulti dropbearkey -t ed25519 -f /tmp/sd/dropbear_ed25519_host_key
fi
/tmp/sd/dropbearmulti dropbear -B -r /tmp/sd/dropbear_ed25519_host_key -p 22

if [ -f /tmp/sd/openfw_mtd7.squashfs ] && [ -x /tmp/sd/openfw_flash ]; then
    echo "[OTA] Flashing /tmp/sd/openfw_mtd7.squashfs -> /dev/mtd7..."
    umount /sp_rom 2>/dev/null
    if /tmp/sd/openfw_flash /dev/mtd7 /tmp/sd/openfw_mtd7.squashfs > /tmp/sd/openfw_flash.log 2>&1; then
        mv -f /tmp/sd/openfw_mtd7.squashfs /tmp/sd/openfw_mtd7.squashfs.done
        sync
        reboot -f
    else
        mv -f /tmp/sd/openfw_mtd7.squashfs /tmp/sd/openfw_mtd7.squashfs.failed
    fi
fi

echo "[4/5] Ladowanie ISP, SC2331, Audio, IR-Cut i PTZ..."
rm -f /etc/sensor /tmp/base-files/cfg
mkdir -p /etc/sensor /tmp/base-files/cfg
cp -f /sp_rom/etc/default_isp/sc2331-t23.bin /etc/sensor/sc2331-t23.bin
cp -f /sp_rom/etc/default_isp/sc2331-t23.bin /tmp/base-files/cfg/sc2331-t23.bin
insmod /sp_rom/lib/modules/3.10.14/tx-isp-t23.ko isp_clk=200000000 isp_clka=600000000 direct_mode=0 isp_memopt=1
insmod /sp_rom/lib/modules/3.10.14/sinfo.ko
echo "cfginput:sc2331 0x30 2 1 cgu_cim 24000000 2 0x3107 0xcb 0x3108 0x5c" > /proc/jz/sinfo/info
echo 1 > /proc/jz/sinfo/info
insmod /sp_rom/config/auto_detect_sensor/modules/sensor_sc2331_t23.ko
insmod /sp_rom/lib/modules/3.10.14/audio.ko spk_gpio=63 spk_level=1
insmod /sp_rom/lib/modules/3.10.14/spi_tmi8150b_ir_cut.ko
insmod /sp_rom/lib/modules/3.10.14/spi_tmi8150b_motor.ko CONFIG_X_MOTOR_MAX_SPEED=440 CONFIG_X_MOTOR_DIRECTION=1 CONFIG_X_MOTOR_FORWARD_DIRECTION=-1 CONFIG_X_MOTOR_MODEL="24BYJ28_64" CONFIG_X_MOTOR_START_ANGLE=0 CONFIG_X_MOTOR_END_ANGLE=340 CONFIG_X_MOTOR_PHY_START_ANGLE=0 CONFIG_X_MOTOR_PHY_END_ANGLE=340 CONFIG_X_MOTOR_CONSTRUCT_MASTER_TEETH=1 CONFIG_X_MOTOR_CONSTRUCT_SLAVE_TEETH=1 CONFIG_X_MOTOR_ACC_AND_DEC_DISABLE=1 CONFIG_Y_MOTOR_MAX_SPEED=440 CONFIG_Y_MOTOR_DIRECTION=1 CONFIG_Y_MOTOR_FORWARD_DIRECTION=1 CONFIG_Y_MOTOR_MODEL="24BYJ28_64" CONFIG_Y_MOTOR_START_ANGLE=-15 CONFIG_Y_MOTOR_END_ANGLE=55 CONFIG_Y_MOTOR_PHY_START_ANGLE=-15 CONFIG_Y_MOTOR_PHY_END_ANGLE=55 CONFIG_Y_MOTOR_CONSTRUCT_MASTER_TEETH=1 CONFIG_Y_MOTOR_CONSTRUCT_SLAVE_TEETH=1 CONFIG_Y_MOTOR_ACC_AND_DEC_DISABLE=1
echo /sbin/mdev > /proc/sys/kernel/hotplug
/sbin/mdev -s

[ -x /tmp/sd/openfw_ircut ] && /tmp/sd/openfw_ircut 0

echo "[5/5] Start openfw_rtsp (1080p25)..."
if [ -x /tmp/sd/openfw_rtsp ]; then
    LD_LIBRARY_PATH=/sp_rom/usr/lib /tmp/sd/openfw_rtsp -f 25 -b 2048 > /tmp/openfw_rtsp.log 2>&1 &
fi

echo "[OPENFW_READY] ssh root@$CAM_IP | rtsp://$CAM_IP/ch0"
[ -x /tmp/sd/openfw_web ] && /tmp/sd/openfw_web -p 80 > /tmp/openfw_web.log 2>&1 &
[ -x /tmp/sd/openfw_r2 ] && /tmp/sd/openfw_r2 > /tmp/openfw_r2.log 2>&1 &

# Calibration + Red/Green LED blink test, then solid Green when ready
if [ -x /tmp/sd/openfw_ptz ]; then
    (
        (
            while true; do
                echo 1 > /sys/class/gpio/gpio43/value 2>/dev/null
                echo 0 > /sys/class/gpio/gpio42/value 2>/dev/null
                usleep 400000 2>/dev/null || sleep 1
                echo 0 > /sys/class/gpio/gpio43/value 2>/dev/null
                echo 1 > /sys/class/gpio/gpio42/value 2>/dev/null
                usleep 400000 2>/dev/null || sleep 1
            done
        ) &
        LED_PID=$!
        /tmp/sd/openfw_ptz init && /tmp/sd/openfw_ptz center
        kill "$LED_PID" 2>/dev/null
        wait "$LED_PID" 2>/dev/null
        echo 0 > /sys/class/gpio/gpio43/value 2>/dev/null
        echo 1 > /sys/class/gpio/gpio42/value 2>/dev/null
    ) > /tmp/openfw_ptz_init.log 2>&1 &
else
    echo 0 > /sys/class/gpio/gpio43/value 2>/dev/null
    echo 1 > /sys/class/gpio/gpio42/value 2>/dev/null
fi
