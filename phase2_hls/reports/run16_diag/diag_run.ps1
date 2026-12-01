param([string]$t, [double]$capGB = 16, [int]$capMin = 15)
$dir = "$PSScriptRoot\$t"; $log = "$dir\synth.log"
Remove-Item $log -ErrorAction SilentlyContinue
Remove-Item "$dir\work" -Recurse -Force -ErrorAction SilentlyContinue
$p = Start-Process cmd.exe -ArgumentList "/c call C:\Xilinx\Vitis\2023.2\settings64.bat >nul && v++ -c --mode hls --config hls_config.cfg --work_dir work > `"$log`" 2>&1" -WorkingDirectory $dir -PassThru -WindowStyle Hidden
$t0 = Get-Date; $peak = 0; $verdict = 'exited'
while (-not $p.HasExited) {
  $m = (Get-Process clang -ErrorAction SilentlyContinue | Measure-Object PrivateMemorySize64 -Sum).Sum / 1GB
  if ($m -gt $peak) { $peak = $m }
  if ($m -gt $capGB) { $verdict = "KILLED: clang $([math]::Round($m,1)) GB > $capGB GB"; taskkill /PID $p.Id /T /F | Out-Null; Get-Process clang -ErrorAction SilentlyContinue | Stop-Process -Force; break }
  if (((Get-Date) - $t0).TotalMinutes -gt $capMin) { $verdict = "KILLED: $capMin min"; taskkill /PID $p.Id /T /F | Out-Null; break }
  if (Select-String -Path $log -Pattern 'Finished Command csynth_design' -Quiet -ErrorAction SilentlyContinue) { Start-Sleep 5; $verdict = 'csynth finished'; taskkill /PID $p.Id /T /F | Out-Null; break }
  Start-Sleep -Milliseconds 500
}
"$t : $verdict ; {0:N1} min ; clang peak {1:N2} GB" -f ((Get-Date) - $t0).TotalMinutes, $peak
Select-String -Path $log -Pattern 'ERROR|Performance. phase' | Select-Object -Last 3 | ForEach-Object { '  ' + $_.Line.Substring(0, [Math]::Min(160, $_.Line.Length)) }
