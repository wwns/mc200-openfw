#!/bin/sh
# OpenFW SoftAP Rescue Watchdog
# If wlan0 fails to associate within 35s (or loses Wi-Fi for 35s),
# starts hostapd on wlan1 (MC200-OpenFW / openfw1234) + openfw_dhcpd on 192.168.4.1.

SP=""
[ -d /sp_rom/openfw ] && SP="/sp_rom"

HOSTAPD_BIN="$SP/usr/sbin/hostapd"
[ -x "$HOSTAPD_BIN" ] || HOSTAPD_BIN="/usr/sbin/hostapd"
DHCPD_BIN="$SP/openfw/openfw_dhcpd"
[ -x "$DHCPD_BIN" ] || DHCPD_BIN="/tmp/sd/openfw_dhcpd"

AP_ACTIVE=0
FAIL_SEC=0
TIMEOUT_SEC=35

is_sta_connected() {
    iwconfig wlan0 2>/dev/null | grep -q "Access Point:" && ! iwconfig wlan0 2>/dev/null | grep -q "Not-Associated"
}

has_sta_ip() {
    ifconfig wlan0 2>/dev/null | grep -q "inet addr:"
}

start_softap() {
    [ "$AP_ACTIVE" = "1" ] && return
    [ -x "$HOSTAPD_BIN" ] || { echo "[softap] hostapd missing"; return; }
    echo "[softap] Starting rescue AP on wlan1 (192.168.4.1, SSID: MC200-OpenFW)..."
    # Stop wpa_supplicant scanning on wlan0 so single-radio WQ9001 stays on ch6 for WPA2 handshake
    killall wpa_supplicant 2>/dev/null
    mkdir -p /var/run/hostapd
    ifconfig wlan1 down 2>/dev/null
    cat > /tmp/hostapd.conf << 'EOF'
interface=wlan1
driver=nl80211
ctrl_interface=/var/run/hostapd
ssid=MC200-OpenFW
hw_mode=g
channel=6
ieee80211n=1
auth_algs=1
wpa=2
wpa_passphrase=openfw1234
wpa_key_mgmt=WPA-PSK
wpa_pairwise=CCMP
rsn_pairwise=CCMP
ignore_broadcast_ssid=0
max_num_sta=8
EOF
    LD_LIBRARY_PATH="$SP/usr/lib:/usr/lib" "$HOSTAPD_BIN" -B /tmp/hostapd.conf >/tmp/hostapd.log 2>&1
    sleep 1
    ifconfig wlan1 192.168.4.1 netmask 255.255.255.0 up 2>/dev/null
    if [ -x "$DHCPD_BIN" ]; then
        killall openfw_dhcpd 2>/dev/null
        "$DHCPD_BIN" wlan1 192.168.4.1 >/tmp/openfw_dhcpd.log 2>&1 &
    fi
    AP_ACTIVE=1
    # Red + Green both ON (amber/orange) to indicate SoftAP Rescue Mode
    echo 1 > /sys/class/gpio/gpio43/value 2>/dev/null
    echo 1 > /sys/class/gpio/gpio42/value 2>/dev/null
}

stop_softap() {
    [ "$AP_ACTIVE" = "0" ] && return
    echo "[softap] STA connected, stopping rescue AP..."
    killall hostapd openfw_dhcpd 2>/dev/null
    ifconfig wlan1 down 2>/dev/null
    AP_ACTIVE=0
    echo 0 > /sys/class/gpio/gpio43/value 2>/dev/null
    echo 1 > /sys/class/gpio/gpio42/value 2>/dev/null
}

while true; do
    if [ -f /tmp/force_softap ]; then
        start_softap
        sleep 5
        continue
    fi

    if is_sta_connected && ! has_sta_ip; then
        [ -x "$SP/openfw/openfw_dhcp" ] && "$SP/openfw/openfw_dhcp" wlan0 >> /tmp/openfw_dhcp.log 2>&1
    fi

    if is_sta_connected && has_sta_ip; then
        FAIL_SEC=0
        stop_softap
    else
        FAIL_SEC=$((FAIL_SEC + 5))
        if [ "$FAIL_SEC" -ge "$TIMEOUT_SEC" ]; then
            start_softap
        fi
    fi
    sleep 5
done
