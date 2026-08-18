param(
    [string]$PortA = "COM17",
    [string]$PortB = "COM6",
    [string]$MessagesA = "800+5800",
    [string]$MessagesB = "400+1200",
    [double]$Interval = 30,
    [switch]$DryRun
)

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$uartTest = Join-Path $scriptDir "uart_test.py"
$preferredPython = "C:\Users\drcle\.platformio\penv\Scripts\python.exe"

if (-not (Test-Path $uartTest)) {
    throw "uart_test.py not found рядом со скриптом: $uartTest"
}

function Get-PythonWithSerial {
    $candidates = @()

    if (Test-Path $preferredPython) {
        $candidates += $preferredPython
    }

    try {
        $pythonCmd = Get-Command python -ErrorAction Stop
        if ($pythonCmd.Source -notin $candidates) {
            $candidates += $pythonCmd.Source
        }
    } catch {
    }

    foreach ($candidate in $candidates) {
        & $candidate -c "import serial" 2>$null
        if ($LASTEXITCODE -eq 0) {
            return $candidate
        }
    }

    throw "Не найден Python с модулем 'serial'. Используйте PlatformIO Python или установите pyserial."
}

$pythonExe = Get-PythonWithSerial

function New-TerminalCommand {
    param(
        [string]$Port,
        [string]$Messages,
        [string]$Title
    )

    return "Set-Location '$scriptDir'; `$Host.UI.RawUI.WindowTitle = '$Title'; & '$pythonExe' '$uartTest' '$Port' --interval $Interval --messages '$Messages'"
}

$commandA = New-TerminalCommand -Port $PortA -Messages $MessagesA -Title "SuperBeacon $PortA"
$commandB = New-TerminalCommand -Port $PortB -Messages $MessagesB -Title "SuperBeacon $PortB"

if ($DryRun) {
    Write-Output "A: $commandA"
    Write-Output "B: $commandB"
    exit 0
}

Start-Process powershell -ArgumentList @(
    "-NoExit",
    "-ExecutionPolicy", "Bypass",
    "-Command", $commandA
)

Start-Process powershell -ArgumentList @(
    "-NoExit",
    "-ExecutionPolicy", "Bypass",
    "-Command", $commandB
)

Write-Output "Opened terminals for $PortA and $PortB"
