param(
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA 'TaskbarOutline')
)

# Refreshes the Taskbar.View.pdb symbols shipped with TaskbarOutline. Run this
# after a Windows update if the taskbar styling stops applying: symbol RVA
# lookups fail when the PDB no longer matches the loaded Taskbar.View.dll.

$ErrorActionPreference = 'Stop'

$taskbarViewCandidates = @(
    'C:\Windows\SystemApps\MicrosoftWindows.Client.Core_cw5n1h2txyewy\Taskbar.View.dll'
)
$taskbarView = $null
foreach ($candidate in $taskbarViewCandidates) {
    if (Test-Path -LiteralPath $candidate) { $taskbarView = $candidate; break }
}
if (-not $taskbarView) {
    $found = Get-ChildItem 'C:\Windows\SystemApps' -Recurse -Filter 'Taskbar.View.dll' -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($found) { $taskbarView = $found.FullName }
}
if (-not $taskbarView) { throw 'Taskbar.View.dll not found' }
Write-Output "module: $taskbarView"

$bytes = [System.IO.File]::ReadAllBytes($taskbarView)

# --- read the CodeView (RSDS) record to build the symbol-server path ---
$peOffset = [BitConverter]::ToInt32($bytes, 0x3C)
$optionalHeader = $peOffset + 24
$magic = [BitConverter]::ToUInt16($bytes, $optionalHeader)
if ($magic -eq 0x20B) {
    $dataDirectory = $optionalHeader + 112   # PE32+
} elseif ($magic -eq 0x10B) {
    $dataDirectory = $optionalHeader + 96    # PE32
} else {
    throw ('unexpected optional header magic: 0x{0:X}' -f $magic)
}
$debugEntry = $dataDirectory + 6 * 8          # IMAGE_DIRECTORY_ENTRY_DEBUG
$debugRva = [BitConverter]::ToUInt32($bytes, $debugEntry)
$debugSize = [BitConverter]::ToUInt32($bytes, $debugEntry + 4)
if ($debugRva -eq 0 -or $debugSize -eq 0) { throw 'no debug directory' }

function Convert-RvaToOffset([byte[]]$data, [int]$pe, [uint32]$rva) {
    $sectionCount = [BitConverter]::ToUInt16($data, $pe + 6)
    $optionalSize = [BitConverter]::ToUInt16($data, $pe + 20)
    $sectionTable = $pe + 24 + $optionalSize
    for ($i = 0; $i -lt $sectionCount; $i++) {
        $entry = $sectionTable + $i * 40
        $virtualSize = [BitConverter]::ToUInt32($data, $entry + 8)
        $virtualAddress = [BitConverter]::ToUInt32($data, $entry + 12)
        $rawPointer = [BitConverter]::ToUInt32($data, $entry + 20)
        if ($rva -ge $virtualAddress -and $rva -lt ($virtualAddress + $virtualSize)) {
            return [int]($rawPointer + ($rva - $virtualAddress))
        }
    }
    return -1
}

$debugOffset = Convert-RvaToOffset $bytes $peOffset $debugRva
if ($debugOffset -lt 0) { throw 'cannot map debug directory' }
$entryCount = [int]($debugSize / 28)
$codeViewOffset = -1
for ($i = 0; $i -lt $entryCount; $i++) {
    $entry = $debugOffset + $i * 28
    $type = [BitConverter]::ToUInt32($bytes, $entry + 12)
    if ($type -eq 2) {
        # PointerToRawData is already a file offset; fall back to the RVA when 0.
        $pointerToRaw = [BitConverter]::ToUInt32($bytes, $entry + 24)
        if ($pointerToRaw -ne 0) {
            $codeViewOffset = [int]$pointerToRaw
        } else {
            $addressOfRaw = [BitConverter]::ToUInt32($bytes, $entry + 20)
            $codeViewOffset = Convert-RvaToOffset $bytes $peOffset $addressOfRaw
        }
        break
    }
}
if ($codeViewOffset -lt 0 -or [System.Text.Encoding]::ASCII.GetString($bytes, $codeViewOffset, 4) -ne 'RSDS') {
    throw 'CodeView record not found'
}

$guidBytes = $bytes[($codeViewOffset + 4)..($codeViewOffset + 19)]
$age = [BitConverter]::ToUInt32($bytes, $codeViewOffset + 20)
$guidText = ('{0:X8}{1:X4}{2:X4}' -f `
        [BitConverter]::ToUInt32($guidBytes, 0), `
        [BitConverter]::ToUInt16($guidBytes, 4), `
        [BitConverter]::ToUInt16($guidBytes, 6))
for ($i = 8; $i -lt 16; $i++) { $guidText += '{0:X2}' -f $guidBytes[$i] }
$symbolKey = $guidText + ('{0:X}' -f $age)
Write-Output "symbol key: $symbolKey"

$url = "https://msdl.microsoft.com/download/symbols/Taskbar.View.pdb/$symbolKey/Taskbar.View.pdb"
$target = Join-Path $InstallDir 'symbols\Taskbar.View.pdb'
New-Item -ItemType Directory -Path (Split-Path $target) -Force | Out-Null

Write-Output "downloading: $url"
$temp = "$target.download"
try {
    Invoke-WebRequest -Uri $url -OutFile $temp -UseBasicParsing -TimeoutSec 300
} catch {
    throw "download failed: $($_.Exception.Message)"
}

$size = (Get-Item -LiteralPath $temp).Length
if ($size -lt 1MB) {
    Remove-Item -LiteralPath $temp -Force
    throw "downloaded file looks too small ($size bytes)"
}
Move-Item -LiteralPath $temp -Destination $target -Force
Write-Output "saved: $target ($([math]::Round($size / 1MB, 1)) MB)"
Write-Output 'Restart the taskbar (or reboot) to pick up the new symbols.'
