# Run from an Administrator PowerShell. Rules affect Private networks/local subnet only.
param([switch]$Remove)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if ((Split-Path -Leaf $root) -eq 'tools') { $root = Split-Path -Parent $root }
$runtime = [IO.Path]::GetFullPath((Join-Path $root 'gow3_pc\out\gow3-probe.exe'))
if (-not (Test-Path -LiteralPath $runtime)) { throw "Runtime missing: $runtime" }
$hasher = [Security.Cryptography.SHA256]::Create()
$suffix = [BitConverter]::ToString($hasher.ComputeHash([Text.Encoding]::UTF8.GetBytes($runtime))).Replace('-','').Substring(0,12)
$hasher.Dispose()
$clientName = "Factions-LAN-client-$suffix"
if ($Remove) {
    Get-NetFirewallRule -Name $clientName -ErrorAction SilentlyContinue | Remove-NetFirewallRule
    return
}
if (-not (Get-NetFirewallRule -Name $clientName -ErrorAction SilentlyContinue)) {
    New-NetFirewallRule -Name $clientName -DisplayName 'Factions experimental LAN gameplay' -Direction Inbound -Action Allow -Protocol UDP -LocalPort 3658,49000 -Program $runtime -Profile Private -RemoteAddress LocalSubnet | Out-Null
}
Write-Host 'Private-network LAN rules are ready. Use -Remove to undo them.'
# Stragglers Online changes on 2026-12-20. See CHANGES.md.
