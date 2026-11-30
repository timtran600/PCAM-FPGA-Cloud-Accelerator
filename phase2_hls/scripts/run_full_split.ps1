# run_full_split.ps1 - full test-split bit-exactness check of the kernel C
# source, run as independent shards of build\tb_native.exe in parallel.
#
#   powershell -File run_full_split.ps1 [-Workers 22] [-Shard 128]
#                                       [-Total 32768] [-OutDir <dir>]
#
# Each shard is `tb_native.exe <n> <artifacts> <first>`: the same
# tb_top.cpp / pcam_infer.cpp, compiled by build_native.bat with the MinGW
# g++ 8.3.0 (not the csim compiler; -Exe build\tb_native_csim.exe selects
# the build_native_csim.bat build with csim's g++ 6.2.0). A shard passes only if its log has both
# "compared    : <n> tiles" and "PASS: <n>/<n>". The summary counts tiles
# from those lines - it never infers a tile was checked from a shard that
# did not report it. Any FAIL stops new shards from starting.

param(
    [int]$Workers = 22,
    [int]$Shard = 128,
    [int]$Total = 32768,
    [int]$Start = 0,         # first tile; only for testing the launcher
    [string]$OutDir = "$PSScriptRoot\build\full_split",
    [string]$Exe = "$PSScriptRoot\build\tb_native.exe"   # or build\tb_native_csim.exe (build_native_csim.bat)
)

$ErrorActionPreference = 'Stop'
$exe = $Exe
$art = (Resolve-Path "$PSScriptRoot\..\..\artifacts").Path -replace '\\', '/'
if (-not (Test-Path $exe)) { throw "missing $exe - run build_native.bat" }
New-Item -ItemType Directory -Force $OutDir | Out-Null
$summary = "$OutDir\summary.txt"

$shards = @()
for ($f = $Start; $f -lt $Total; $f += $Shard) {
    $shards += [pscustomobject]@{ First = $f; N = [Math]::Min($Shard, $Total - $f) }
}

"start      : $(Get-Date -Format o)" | Set-Content $summary
"exe        : $exe" | Add-Content $summary
"exe sha256 : $((Get-FileHash $exe).Hash)" | Add-Content $summary
"src sha256 : $((Get-FileHash "$PSScriptRoot\..\src\pcam_infer.cpp").Hash)" | Add-Content $summary
"tb sha256  : $((Get-FileHash "$PSScriptRoot\..\tb\tb_top.cpp").Hash)" | Add-Content $summary
"shards     : $($shards.Count) x $Shard tiles, $Workers workers, total $Total" | Add-Content $summary

$running = @{}
$next = 0
$failed = $false
$passTiles = 0
$done = 0

function Test-ShardResult($s) {
    $log = Join-Path $OutDir ("shard_{0:D5}.log" -f $s.First)
    $txt = Get-Content $log -Raw
    $okCmp = $txt -match ("compared    : {0} tiles \(global {1}\.\." -f $s.N, $s.First)
    $okPass = $txt -match ("PASS: {0}/{0} tiles bit-exact" -f $s.N)
    return ($okCmp -and $okPass)
}

while ($next -lt $shards.Count -or $running.Count -gt 0) {
    while (-not $failed -and $running.Count -lt $Workers -and $next -lt $shards.Count) {
        $s = $shards[$next]; $next++
        $log = Join-Path $OutDir ("shard_{0:D5}.log" -f $s.First)
        $p = Start-Process -FilePath $exe -ArgumentList "$($s.N)", $art, "$($s.First)" `
             -NoNewWindow -PassThru -RedirectStandardOutput $log
        $null = $p.Handle   # keep the handle so ExitCode is readable later
        $running[$p.Id] = [pscustomobject]@{ P = $p; S = $s }
    }
    Start-Sleep -Seconds 5
    foreach ($id in @($running.Keys)) {
        $r = $running[$id]
        if (-not $r.P.HasExited) { continue }
        $running.Remove($id)
        $done++
        if ($r.P.ExitCode -eq 0 -and (Test-ShardResult $r.S)) {
            $passTiles += $r.S.N
        } else {
            $failed = $true
            "FAIL shard first=$($r.S.First) n=$($r.S.N) exit=$($r.P.ExitCode) - see shard_{0:D5}.log" -f $r.S.First |
                Add-Content $summary
        }
        "progress   : $done/$($shards.Count) shards, $passTiles tiles PASS, $(Get-Date -Format o)" |
            Set-Content "$OutDir\progress.txt"
    }
}

"end        : $(Get-Date -Format o)" | Add-Content $summary
$want = $Total - $Start
"compared   : $passTiles tiles in passing shards (of $want requested, tiles $Start..$($Total - 1))" | Add-Content $summary
if (-not $failed -and $passTiles -eq $want) {
    "RESULT     : PASS: $passTiles/$want tiles bit-exact against the golden model" | Add-Content $summary
    exit 0
}
"RESULT     : FAIL (see FAIL lines above; shards not started after the first failure)" | Add-Content $summary
exit 1
