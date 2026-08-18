param(
    [Parameter(Mandatory = $true)]
    [string]$Port,
    [string]$Messages = "400+1200",
    [double]$Interval = 30
)

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$uartTest = Join-Path $scriptDir "uart_test.py"
$preferredPython = "C:\Users\drcle\.platformio\penv\Scripts\python.exe"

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

    throw "Не найден Python с модулем 'serial'."
}

$pythonExe = Get-PythonWithSerial
Set-Location $scriptDir
& $pythonExe $uartTest $Port --interval $Interval --messages $Messages
