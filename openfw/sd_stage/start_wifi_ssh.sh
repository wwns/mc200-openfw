#!/bin/sh
# OpenFW Stage 1: Wi-Fi (WQ9001 hawk_usb.ko) + Dropbear SSH z karty SD
# Przed uruchomieniem ustaw swoje SSID/haslo w /tmp/sd/wpa.conf oraz IP ponizej.

CAM_IP="192.168.77.21"
NETMASK="255.255.255.0"
GW_IP="192.168.77.1"

mkdir -p /dev/pts /var/run/wpa_supplicant /tmp/etc
mount -t devpts devpts /dev/pts 2>/dev/null
[ -e /dev/ptmx ]    || mknod /dev/ptmx c 5 2
[ -e /dev/tty ]     || mknod /dev/tty c 5 0
[ -e /dev/random ]  || mknod /dev/random c 1 8
[ -e /dev/urandom ] || mknod /dev/urandom c 1 9

# Zezwol na logowanie root przez dropbear (-B = puste haslo na czas testow z UART)
cp -a /etc/* /tmp/etc/ 2>/dev/null
echo "root::0:0:root:/tmp:/bin/sh" > /tmp/etc/passwd
rm -f /tmp/etc/shadow
mount -o bind /tmp/etc /etc

echo "[1/4] Ladowanie sterownika Wi-Fi WQ9001 (kdms.ko + gpio.ko + hawk_usb.ko)..."
insmod /lib/modules/3.10.14/kdms.ko 2>/dev/null
insmod /lib/modules/3.10.14/gpio.ko 2>/dev/null
insmod /lib/modules/3.10.14/hawk_usb.ko
sleep 2
ifconfig wlan0 up

echo "[2/4] Laczenie z Wi-Fi przez wpa_supplicant..."
/usr/sbin/wpa_supplicant -B -i wlan0 -c /tmp/sd/wpa.conf
sleep 5

echo "[3/4] Ustawianie IP $CAM_IP..."
ifconfig wlan0 "$CAM_IP" netmask "$NETMASK" up
route add default gw "$GW_IP" 2>/dev/null
ifconfig wlan0

echo "[4/4] Start Dropbear SSH na porcie 22..."
if [ ! -f /tmp/sd/dropbear_ed25519_host_key ]; then
    /tmp/sd/dropbearmulti dropbearkey -t ed25519 -f /tmp/sd/dropbear_ed25519_host_key
fi
/tmp/sd/dropbearmulti dropbear -B -r /tmp/sd/dropbear_ed25519_host_key -p 22

echo "[OK] Sprobuj z PC: ssh root@$CAM_IP (puste haslo, Enter)"
