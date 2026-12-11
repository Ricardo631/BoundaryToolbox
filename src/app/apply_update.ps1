$ErrorActionPreference = 'Stop'
$Stage = Split-Path -Parent $Source
$Backup = Join-Path $Stage 'backup'
$Exe = Join-Path $Root 'BRT.exe'
$Journal = New-Object System.Collections.ArrayList
function Log([string]$Message) { Add-Content -LiteralPath $LogPath -Encoding UTF8 -Value ("{0:o} {1}" -f (Get-Date), $Message) }
function Assert-Plain([string]$Path) {
    $item = Get-Item -Force -LiteralPath $Path -ErrorAction SilentlyContinue
    if ($null -ne $item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Link in update path: $Path" }
}
function Launch-Brt { Start-Process -FilePath $Exe -WorkingDirectory $Root -PassThru }
$stopped = $false
try {
    $old = Get-Process -Id $WaitId -ErrorAction SilentlyContinue
    if ($old -and !$old.WaitForExit(45000)) { throw 'BRT did not exit; files unchanged' }
    $stopped = $true
    Assert-Plain $Root
    [void][IO.Directory]::CreateDirectory($Backup)
    $plan = @(foreach ($file in (Get-ChildItem -LiteralPath $Source -File -Recurse -Force)) {
        $rel = $file.FullName.Substring($Source.Length + 1)
        $dest = Join-Path $Root $rel
        for ($p = $dest; $p -ne $Root; $p = Split-Path -Parent $p) { Assert-Plain $p }
        if ([IO.Directory]::Exists($dest)) { throw "Expected a regular file: $dest" }
        [pscustomobject]@{ Src=$file.FullName; Dest=$dest; Saved=(Join-Path $Backup $rel); HadOld=[IO.File]::Exists($dest); Installed=$false }
    })
    foreach ($item in ($plan | Sort-Object { $_.Dest -ieq $Exe }, Dest)) {
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($item.Dest))
        if ($item.HadOld) {
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($item.Saved))
            [IO.File]::Move($item.Dest, $item.Saved)
        }
        [void]$Journal.Add($item)
        [IO.File]::Move($item.Src, $item.Dest)
        $item.Installed = $true
    }
    $started = Launch-Brt
    if ($started.WaitForExit(1600)) { throw "Updated BRT exited at startup: $($started.ExitCode)" }
} catch {
    $failure = $_.Exception.Message
    $rollbackOk = $true
    for ($n = $Journal.Count - 1; $n -ge 0; $n--) {
        $item = $Journal[$n]
        try {
            if ($item.Installed) { [IO.File]::Delete($item.Dest) }
            if ($item.HadOld) { [IO.File]::Move($item.Saved, $item.Dest) }
        } catch { $rollbackOk = $false; Log "Restore failed: $($item.Dest): $_" }
    }
    Log "Update failed: $failure; rollback completed: $rollbackOk"
    if ($stopped -and $rollbackOk) { try { $null = Launch-Brt } catch { Log "Could not reopen prior version: $_" } }
    Add-Type -AssemblyName System.Windows.Forms
    [void][Windows.Forms.MessageBox]::Show("BRT update failed: $failure`nRollback completed: $rollbackOk`nLog: $LogPath", 'BRT Update')
    exit 1
}
Log 'Installed player package; BRT restarted'
# Only clean the unique generated staging directory after confirmed process startup.
if ((Split-Path -Parent $Stage) -ieq $Root -and (Split-Path -Leaf $Stage) -match '^\.brt-update-[0-9a-f-]{36}$') {
    try { Remove-Item -LiteralPath $Stage -Recurse -Force } catch { Log "Staging cleanup failed: $_" }
}
