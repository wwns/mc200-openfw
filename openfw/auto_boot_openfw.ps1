param(
    [string]$PortName = "COM4",
    [int]$BaudRate = 115200
)

$sp = New-Object System.IO.Ports.SerialPort $PortName, $BaudRate, 'None', 8, 'One'
$sp.DtrEnable = $false
$sp.RtsEnable = $false

try {
    $sp.Open()
} catch {
    Write-Host "Blad otwarcia $PortName (zamknij PuTTY!): $_" -ForegroundColor Red
    exit 1
}

function Send-Line([string]$line) {
    $sp.Write($line + "`r")
}

function Wait-For([string]$pattern, [int]$timeoutSec = 20) {
    $deadline = (Get-Date).AddSeconds($timeoutSec)
    $buf = ""
    while ($sp.IsOpen -and (Get-Date) -lt $deadline) {
        $chunk = $sp.ReadExisting()
        if ($chunk) {
            Write-Host -NoNewline $chunk
            $buf += $chunk
            if ($buf.Length -gt 2048) { $buf = $buf.Substring($buf.Length - 2048) }
            if ($buf -match $pattern) { return $true }
        }
        Start-Sleep -Milliseconds 10
    }
    return $false
}

Write-Host "Nasluch na $PortName... Podlacz zasilanie 9V do kamery MC200" -ForegroundColor Cyan

try {
    # 1. Zatrzymaj Autobooting
    if (-not (Wait-For 'Autobooting' 120)) { throw "Timeout oczekiwania na Autobooting" }
    for ($i = 0; $i -lt 10; $i++) {
        if (-not $sp.IsOpen) { break }
        $sp.Write("slp`r")
        Start-Sleep -Milliseconds 35
    }
    if (-not (Wait-For 'isvp_t23#' 5)) { throw "Nie udalo sie zatrzymac U-Boota" }

    # 2. Wylacz watchdog w U-Boot i uruchom kernel z RAM
    Write-Host "`n[1/3] Konfiguracja U-Boota i start kernela..." -ForegroundColor Yellow
    Send-Line "watchdog 0"
    Start-Sleep -Milliseconds 150
    Send-Line "setenv bootargs console=ttyS1,115200n8 mem=41M@0x0 rmem=23M@0x2900000 rootwait rootfstype=squashfs ro mtdparts=spi_nor.0 root=/dev/mtdblock6 rw spdev=/dev/mtdblock7 noinitrd init=/bin/sh jz_wdt.heartbeat=2048 jz_wdt.nowayout=0"
    Start-Sleep -Milliseconds 150
    Send-Line "sf probe 0"
    Start-Sleep -Milliseconds 250
    Send-Line "sf read 0x80600000 0x70200 0x150000"
    Start-Sleep -Milliseconds 700
    Send-Line "bootm 0x80600000"

    if (-not (Wait-For 'BusyBox v1\.19\.4' 15)) { throw "Kernel nie wszedl do BusyBox" }
    Start-Sleep -Milliseconds 1500

    # 3. Montowanie SD i odpalenie boot_openfw.sh (krotkimi liniami, zeby nie zgubic znakow w FIFO UART)
    Write-Host "`n[2/3] Montowanie /sp_rom + karty SD i start Wi-Fi/SSH..." -ForegroundColor Yellow
    $initLines = @(
        "mount -t proc proc /proc",
        "mount -t sysfs sysfs /sys",
        "mount -t tmpfs tmpfs /tmp",
        "mount -t tmpfs tmpfs /dev",
        "mknod /dev/null c 1 3",
        "mknod /dev/watchdog c 10 130",
        "printf 'V' > /dev/watchdog",
        "mknod /dev/mtdblock7 b 31 7",
        "mount -t squashfs /dev/mtdblock7 /sp_rom",
        "insmod /sp_rom/lib/modules/3.10.14/mmc_core.ko",
        "insmod /sp_rom/lib/modules/3.10.14/mmc_block.ko",
        "insmod /sp_rom/lib/modules/3.10.14/jzmmc_v12.ko",
        "sleep 2",
        "mknod /dev/mmcblk0 b 179 0",
        "mkdir -p /tmp/sd",
        "mount /dev/mmcblk0 /tmp/sd",
        "ls -la /tmp/sd",
        "if [ -f /tmp/sd/boot_openfw.sh ]; then sh /tmp/sd/boot_openfw.sh; else sh /tmp/sd/start_wifi_ssh.sh; fi"
    )
    foreach ($line in $initLines) {
        Send-Line $line
        Start-Sleep -Milliseconds 150
    }

    if (Wait-For '\[OPENFW_READY\]' 25) {
        Write-Host "`n[3/3] GOTOWE! Mozesz sie laczyc: ssh root@192.168.77.21" -ForegroundColor Green
    } else {
        Write-Host "`n[UWAGA] Nie wykryto [OPENFW_READY] - sprawdz log powyzej." -ForegroundColor Yellow
    }
} finally {
    if ($sp.IsOpen) { $sp.Close() }
    $sp.Dispose()
}
