$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
# Keep this script ASCII for Windows PowerShell 5.1. Refuse a busy demo port.
$probe = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 55000)
try { $probe.Start() }
catch { throw 'Port 55000 is occupied. Exit the previous server with /quit, then run make show again.' }
finally { $probe.Stop() }
Start-Process -FilePath $env:ComSpec -ArgumentList '/k', 'title Chat-Server & server.exe' -WorkingDirectory $PSScriptRoot
Start-Sleep -Milliseconds 1000
foreach ($nickname in @('user1','user2','user3')) {
    Start-Process -FilePath $env:ComSpec -ArgumentList '/k', "title Client-$nickname & client.exe $nickname" -WorkingDirectory $PSScriptRoot
}
Write-Host 'Launched server and 3 clients (user1, user2, user3). Type messages or /quit to exit.'
