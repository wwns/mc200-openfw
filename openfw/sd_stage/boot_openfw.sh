#!/bin/sh
# OpenFW Stage 1: kompletny start Wi-Fi + Dropbear SSH z karty SD (zero zapisow na flash)
# Zaklada, ze /proc, /sys, /tmp, /dev, /sp_rom i /tmp/sd sa juz zamontowane
# (albo montuje brakujace elementy automatycznie).

CAM_IP="192.168.77.21"
NETMASK="255.255.255.0"
GW_IP="192.168.77.1"

grep -q " /proc " /proc/mounts 2>/dev/null || mount -t proc proc /proc
grep -q " /sys " /proc/mounts 2>/dev/null  || mount -t sysfs sysfs /sys
grep -q " /tmp " /proc/mounts 2>/dev/null  || mount -t tmpfs tmpfs /tmp

# Wylacz hardware watchdog (wymaga jz_wdt.nowayout=0 w bootargs)
[ -e /dev/watchdog ] || mknod /dev/watchdog c 10 130
printf 'V' > /dev/watchdog 2>/dev/null

mkdir -p /dev/pts /var/run/wpa_supplicant /tmp/etc
grep -q " /dev/pts " /proc/mounts 2>/dev/null || mount -t devpts devpts /dev/pts
[ -e /dev/null ]    || mknod /dev/null c 1 3
[ -e /dev/ptmx ]    || mknod /dev/ptmx c 5 2
[ -e /dev/tty ]     || mknod /dev/tty c 5 0
[ -e /dev/random ]  || mknod /dev/random c 1 8
[ -e /dev/urandom ] || mknod /dev/urandom c 1 9

# Przygotuj /etc w RAM (/tmp/etc) z zapisanym haslem z karty SD lub pustym haslem
if ! grep -q " /etc " /proc/mounts 2>/dev/null; then
    cp -a /etc/* /tmp/etc/ 2>/dev/null
    if [ -f /tmp/sd/root_passwd.line ]; then
        grep -v '^root:' /tmp/etc/passwd > /tmp/etc/passwd.new
        cat /tmp/sd/root_passwd.line /tmp/etc/passwd.new > /tmp/etc/passwd
        rm -f /tmp/etc/passwd.new
    else
        echo "root::0:0:root:/tmp:/bin/sh" > /tmp/etc/passwd
    fi
    rm -f /tmp/etc/shadow
    grep -q '^/bin/sh$' /tmp/etc/shells 2>/dev/null || echo "/bin/sh" >> /tmp/etc/shells
    mount -o bind /tmp/etc /etc
fi

echo "[1/4] Ladowanie sterownikow Wi-Fi WQ9001..."
lsmod | grep -q '^kdms '     || insmod /lib/modules/3.10.14/kdms.ko
lsmod | grep -q '^gpio '     || insmod /lib/modules/3.10.14/gpio.ko
lsmod | grep -q '^hawk_usb ' || insmod /lib/modules/3.10.14/hawk_usb.ko
sleep 2
ifconfig wlan0 up

echo "[2/4] Laczenie z Wi-Fi..."
killall wpa_supplicant 2>/dev/null
/usr/sbin/wpa_supplicant -B -i wlan0 -c /tmp/sd/wpa.conf
sleep 5

echo "[3/4] Ustawianie IP $CAM_IP..."
ifconfig wlan0 "$CAM_IP" netmask "$NETMASK" up
route add default gw "$GW_IP" 2>/dev/null
ifconfig wlan0

echo "[4/4] Start Dropbear SSH (port 22)..."
killall dropbearmulti 2>/dev/null
if [ ! -f /tmp/sd/dropbear_ed25519_host_key ]; then
    /tmp/sd/dropbearmulti dropbearkey -t ed25519 -f /tmp/sd/dropbear_ed25519_host_key
fi
/tmp/sd/dropbearmulti dropbear -B -r /tmp/sd/dropbear_ed25519_host_key -p 22

echo "[OPENFW_READY] ssh root@$CAM_IP"
