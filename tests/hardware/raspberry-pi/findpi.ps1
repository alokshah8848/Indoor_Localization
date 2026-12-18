$deadline = (Get-Date).AddMinutes(10)
while ((Get-Date) -lt $deadline) {
  try { $r = Resolve-DnsName secureedge.local -ErrorAction Stop -QuickTimeout | Where-Object IPAddress; if ($r) { "FOUND mdns $($r[0].IPAddress)"; exit 0 } } catch {}
  1..254 | ForEach-Object -Parallel {
    $ip = "192.168.1.$_"; $c = New-Object Net.Sockets.TcpClient
    try { if ($c.ConnectAsync($ip,22).Wait(700) -and $c.Connected) { "SSH $ip" } } catch {} finally { $c.Dispose() }
  } -ThrottleLimit 64 | ForEach-Object { "FOUND $_" ; $found = $true }
  $pi = Get-NetNeighbor -AddressFamily IPv4 -InterfaceAlias Wi-Fi -ErrorAction SilentlyContinue | Where-Object { $_.LinkLayerAddress -match '^(2C-CF-67|D8-3A-DD|DC-A6-32|E4-5F-01|B8-27-EB|28-CD-C1|88-A2-9E)' }
  if ($pi) { "FOUND pi-mac $($pi.IPAddress) $($pi.LinkLayerAddress)"; exit 0 }
  # ssh-only hits are not proof of a Pi (routers run ssh too)
  Start-Sleep 20
}
"NOT FOUND after 10 min"
