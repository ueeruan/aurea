# Monta o instalador do Aurea PC, sem baixar nada (o compilador C# já vem no Windows).
#   build.ps1 -App <pasta do programa pronto> -Version 1.1.5 -Out <arquivo.exe>
param([Parameter(Mandatory)][string]$App, [Parameter(Mandatory)][string]$Version, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
if (Select-String -Quiet 'PC_TEST: Boolean = true' "$PSScriptRoot\..\build\generated\aureaR\com\aurea\aurea\BuildConfig.kt") { throw 'O programa foi montado com -PaureaPcTest (sem conta): monte de novo sem ele.' }
$here = $PSScriptRoot; $root = (Resolve-Path "$here\..\..").Path; $tmp = "$root\desktop\build\installer"
New-Item -ItemType Directory -Force $tmp | Out-Null
$net = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319"
# O Windows pediria administrador para um programa chamado "Setup" sem este manifesto.
@'
<?xml version="1.0" encoding="utf-8"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security></trustInfo>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1"><application><supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/></application></compatibility>
  <application xmlns="urn:schemas-microsoft-com:asm.v3"><windowsSettings><dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true</dpiAware><longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware></windowsSettings></application>
</assembly>
'@ | Set-Content "$tmp\app.manifest" -Encoding UTF8
"using System.Reflection; [assembly: AssemblyVersion(`"$Version.0`")] [assembly: AssemblyFileVersion(`"$Version.0`")]" | Set-Content "$tmp\version.cs" -Encoding UTF8
function Invoke-Csc($target, [string[]]$extra) {
    & "$net\csc.exe" /nologo /codepage:65001 /optimize+ /platform:x64 /target:winexe "/out:$target" "/win32icon:$root\desktop\icon\aurea.ico" "/win32manifest:$tmp\app.manifest" `
        "/lib:$net\WPF" /r:PresentationCore.dll /r:PresentationFramework.dll /r:WindowsBase.dll /r:System.Xaml.dll /r:System.Windows.Forms.dll /r:Microsoft.CSharp.dll /r:System.Core.dll `
        "/resource:$root\android\app\src\main\res\drawable-xxxhdpi\splash_logo.png,logo" @extra "$here\AureaSetup.cs" "$tmp\version.cs"
    if ($LASTEXITCODE) { throw "csc $LASTEXITCODE" }
}
# O desinstalador é o mesmo programa sem o pacote; vai dentro do instalador.
Invoke-Csc "$tmp\remove.exe" @()
Invoke-Csc "$tmp\setup.exe" @("/resource:$tmp\remove.exe,stub")
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$p = Start-Process "$tmp\setup.exe" -ArgumentList '/build', "`"$tmp\setup.exe`"", "`"$App`"", $Version, "`"$Out`"" -PassThru -Wait
if ($p.ExitCode) { throw (Get-Content "$env:TEMP\aurea-setup.log" -Raw) }
Get-Item $Out | Select-Object Name, @{ n = 'MB'; e = { [int]($_.Length / 1MB) } }
