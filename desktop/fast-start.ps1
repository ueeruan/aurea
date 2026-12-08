# Deixa as classes do Aurea PC prontas para abrir mais rápido (arquivos CDS do Java).
# Rodar depois de createDistributable:  fast-start.ps1 -App <pasta do programa> -Data <pasta de dados de teste> [-Open <projeto>]
param([Parameter(Mandatory)][string]$App, [Parameter(Mandatory)][string]$Data, [string]$Open = '', [int]$Seconds = 15)
$App = (Resolve-Path $App).Path
$exe = Join-Path $App 'Aurea PC.exe'; $cfg = Join-Path $App 'app\Aurea PC.cfg'
Remove-Item (Join-Path $App 'app\aurea.jsa') -Force -ErrorAction SilentlyContinue
# 1. As classes do próprio Java: o programa roda uma vez só para gravá-las.
$text = [IO.File]::ReadAllText($cfg)
(Get-Item $cfg).IsReadOnly = $false
try {
    $keep = $text -split "`r?`n" | Where-Object { $_ -notlike 'java-options=-X*' }
    [IO.File]::WriteAllLines($cfg, [string[]]($keep + 'java-options=-Xshare:dump'))
    $p = Start-Process $exe -PassThru; if (-not $p.WaitForExit(90000)) { $p.Kill() }
} finally { [IO.File]::WriteAllText($cfg, $text) }
# 2. As do Aurea (-Seconds 0 pula: o arquivo nasce ao fechar o primeiro uso): abre com dados de teste, espera e fecha; o Java grava ao sair.
if ($Seconds -le 0) { return }
$env:APPDATA = Join-Path $Data 'Roaming'; $env:LOCALAPPDATA = Join-Path $Data 'Local'; $env:AUREA_AUDIO_SILENT = '1'
$p = if ($Open) { Start-Process $exe -ArgumentList "`"$Open`"" -PassThru } else { Start-Process $exe -PassThru }
Start-Sleep $Seconds
# Fecha pela janela do próprio programa (MainWindowHandle às vezes devolve uma janela do Windows).
Add-Type 'using System; using System.Runtime.InteropServices; public class AureaWin { [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowExW(IntPtr p, IntPtr a, string c, string t); [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p); [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l); public static void Close(uint id) { var h = IntPtr.Zero; while ((h = FindWindowExW(IntPtr.Zero, h, "SunAwtFrame", null)) != IntPtr.Zero) { uint o; GetWindowThreadProcessId(h, out o); if (o == id) PostMessageW(h, 16, IntPtr.Zero, IntPtr.Zero); } } }'
Get-Process 'Aurea PC' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | ForEach-Object { [AureaWin]::Close([uint32]$_.Id) }
if (-not $p.WaitForExit(60000)) { $p.Kill() }
Get-Item (Join-Path $App 'runtime\bin\server\classes.jsa'), (Join-Path $App 'app\aurea.jsa') | Select-Object Name, Length
