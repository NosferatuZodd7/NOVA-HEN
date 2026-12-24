# Hardware test from Windows (PowerShell sheet)

A short path through [HARDWARE_TEST_PLAN.md](HARDWARE_TEST_PLAN.md) for a
Windows PC without WSL, with exact PowerShell commands. It does not replace the
plan: the step IDs (L1, N2, A5 ...) are the plan's, its expected results are
the reference, and the results go into its results sheet (plan section 8).
Read plan sections 1 to 3 once before starting. The PS4 comes first; the
[PS5 variant](#ps5-variant) lists what changes.

Nothing here puts a console into homebrew state: do that first with the
activator you use, as it documents. Every command below runs on the PC.

Tested so far: the Windows tools are built and smoke-tested in CI against the
mock Bridge only (build verified). `nova-watch.exe` has paired with a PS4
(plan section 10); `nova-conformance.exe` has never run against a console.

## 0. Values used below

Windows PowerShell 5.1 (built into Windows 10 and 11) or PowerShell 7. Open
one window per terminal (A, B, C) and paste this block into each of them, with
your own values. The addresses here are documentation examples; never put
your real ones in anything you share (section 9).

```powershell
$Ip     = '192.0.2.20'     # the PS4 on your private LAN
$Loader = 9021             # the activator's network ELF loader port, as it documents
$Ftp    = 2121             # the activator's FTP port, as it documents
$Elf    = 'nova-hen-ps4.elf'
$Url    = "ws://${Ip}:7710/nova/v1"
Set-Location "$HOME\nova-test"   # created in step 1
```

## 1. Download and check the CI artifacts (plan 1.4, 1.5)

Take all three from the **same CI run** of the NOVA-HEN commit under test (the
run's page, section **Artifacts**), so that `nova-conformance.exe` is built
from the NOVA-SDK commit that the ELF pins:

| Artifact | Holds |
|---|---|
| `nova-hen-ps4-elf` | `nova-hen-ps4.elf`, `nova-hen-ps4.elf.sha256` |
| `nova-watch-windows-x64` | `nova-watch.exe`, `nova-watch.exe.sha256` |
| `nova-conformance-windows-x64` | `nova-conformance.exe`, `nova-conformance.exe.sha256` |

With the browser, save the three zips into `Downloads`, then:

```powershell
New-Item -ItemType Directory -Force "$HOME\nova-test" | Out-Null; Set-Location "$HOME\nova-test"
'nova-hen-ps4-elf','nova-watch-windows-x64','nova-conformance-windows-x64' |
  ForEach-Object { Expand-Archive "$HOME\Downloads\$_.zip" -DestinationPath . -Force }
```

Or with the GitHub CLI: `gh run download <run-id> -R NosferatuZodd7/NOVA-HEN -n <artifact>`
for each of the three, inside `$HOME\nova-test`.

Check every file against its `.sha256`, then clear the download mark so
Windows runs the two tools without asking:

```powershell
'nova-hen-ps4.elf','nova-watch.exe','nova-conformance.exe' | ForEach-Object {
  $want = (Get-Content "$_.sha256").Split(' ')[0]
  $got  = (Get-FileHash $_ -Algorithm SHA256).Hash
  '{0}: {1}' -f $_, ($(if ($got -eq $want) { 'OK' } else { "MISMATCH, do not use ($got)" }))
}
Unblock-File .\nova-watch.exe, .\nova-conformance.exe
.\nova-conformance.exe --help
```

Expected: three `OK` lines, then the tool's usage text. Stop at any
`MISMATCH`. Record the NOVA-HEN commit and the ELF's full SHA-256 (the
`.sha256` file) in the results.

## 2. Send the ELF and watch its output (plan L1, L2, L3, L6)

Terminal **A**. This does what `socat` does in the plan: it sends the file,
closes the sending half, then prints everything the loader sends back
(NOVA's output) and keeps a copy in `terminal-a.log`. Keep this window open for
the whole test: closing it closes the loader's connection, and NOVA then
shows new pairing codes on the TV only (plan A11, not tried on a console yet).

```powershell
$c = [Net.Sockets.TcpClient]::new($Ip, $Loader); $s = $c.GetStream()
$b = [IO.File]::ReadAllBytes((Resolve-Path $Elf)); $s.Write($b, 0, $b.Length); $s.Flush()
$c.Client.Shutdown([Net.Sockets.SocketShutdown]::Send)
$r = [IO.StreamReader]::new($s)
& { while ($true) { $t = $r.ReadLineAsync(); while (-not $t.Wait(500)) {}; if ($null -eq $t.Result) { break }; $t.Result } } |
  Tee-Object -FilePath .\terminal-a.log -Append
```

Expected (plan L2): log lines such as `... info [runtime] NOVA runtime ready on
platform ps4 (unlisted)` and `... info [transport] listening on 127.0.0.1:7710`,
then `NOVA Runtime (PS4): Bridge listening on port 7710`. A failure is one line
`NOVA: runtime failed: ...` or `NOVA: bridge failed: ...` (L3): record it.
Ctrl-C only stops the reading; `$c.Close()` (or closing the window) then closes
the loader's connection.

Terminal **B**, after the banner (plan L4, L5, L6):

```powershell
Test-NetConnection $Ip -Port 7710 -InformationLevel Quiet       # L4, expect: False (loopback only)
curl.exe -s "ftp://${Ip}:$Ftp/data/nova/"                        # L5, the files of plan section 2
curl.exe -s "ftp://${Ip}:$Ftp/data/nova/logs/nova.log" -o nova.log; Get-Content nova.log   # L6
```

`curl.exe` is part of Windows 10 (1803 and later) and 11; it logs in to the
activator's FTP anonymously. OrbisLink's FTP page or any FTP client does the
same.

## 3. LAN binding for the test (plan N1 to N5)

Protocol v1 has no TLS: do this only on your private network, only for the
test (plan section 3).

1. **N1, stop NOVA.** The console has no shell: use the activator's function
   that ends a payload if it has one, otherwise restart the console and put it
   back into homebrew state with your activator. Close terminal A.
2. **N2, edit `config.json`** (terminal B; keep the original):

   ```powershell
   curl.exe -s "ftp://${Ip}:$Ftp/data/nova/config.json" -o config.json
   Copy-Item config.json config.original.json
   $cfg = Get-Content config.json -Raw | ConvertFrom-Json
   $cfg.bridge.lan_enabled = $true
   $cfg.bridge.lan_bind_address = $Ip
   $cfg | ConvertTo-Json -Depth 20 | Set-Content config.json -Encoding ascii
   curl.exe -s -T config.json "ftp://${Ip}:$Ftp/data/nova/"
   ```

   `-Encoding ascii` matters: Windows PowerShell 5.1 would otherwise write a
   byte-order mark or UTF-16.
3. **N3, send the ELF again** in a new terminal A (section 2). Expected:
   `... warn [transport] LAN access enabled: traffic is not encrypted (no TLS in protocol v1)`
   and `... info [transport] listening on 192.0.2.20:7710` (your address).
4. **N4** in terminal B: `Test-NetConnection $Ip -Port 7710 -InformationLevel Quiet`,
   expect `True`.

## 4. Pair (plan A2 with `nova-watch.exe`, A13)

Terminal B:

```powershell
.\nova-watch.exe --host $Ip --store nova-watch.json --pair
```

When it asks for the code, read the newest `NOVA pairing code for 'nova-watch': <6 digits>`
line in terminal A, type it, press Enter, within 120 s. Expected: `nova-watch: paired as d-...; credential saved to nova-watch.json (...)`,
then `nova-watch: watching all events; Ctrl-C stops`. The store is encrypted
for your Windows account and holds the device secret: never share it.

A13: the same code should also appear on the TV as a toast
`NOVA pairing code: <6 digits> (for 'nova-watch')`. Terminal A then shows
`... info [auth] (p-...) pairing toast: <outcome>`: record the outcome
(plan A13 explains each one) and whether the toast showed.

Stop with Ctrl-C (exit status 0; `$LASTEXITCODE` shows it).

## 5. Conformance (plan section 4)

Terminal B. Pair nothing else while it runs. Each run asks for a code twice
(the draft 1.2 checks pair a second device): each time type the **newest**
code line from terminal A. Code lines of the `pairing.*` checks that it does
not ask for need no input.

Without `--limits`:

```powershell
.\nova-conformance.exe $Url --code-stdin --revoke-self | Tee-Object conformance.txt
"exit $LASTEXITCODE"
```

With `--limits` (slow and disruptive: afterwards this PC cannot pair or log in
for about a minute; plan section 4):

```powershell
.\nova-conformance.exe $Url --code-stdin --limits --revoke-self | Tee-Object conformance-limits.txt
"exit $LASTEXITCODE"
```

Expected for both: `exit 0` and a last line `<n> passed, 0 failed, <m> skipped`.
The expected skips and how the counts compare with the host reference are in
plan section 4 and [BASELINE_BUILDS.md](BASELINE_BUILDS.md); record both
counts and every skipped id. Add `--json` for a report file instead of the
lines. Wait two minutes before the next step.

## 6. Events (plan A5, A6)

Terminal B, logged in from the stored credential (no `--pair`):

```powershell
.\nova-watch.exe --host $Ip --store nova-watch.json | Tee-Object events.jsonl
```

Terminal C, a second client from the same store; stop it with Ctrl-C after
`watching all events`:

```powershell
.\nova-watch.exe --host $Ip --store nova-watch.json
```

Expected in terminal B, one JSON line each: `device.connected`,
`session.started`, then after the Ctrl-C `session.ended` with the same
`session_id` and `device.disconnected`. `seq` may skip numbers (plan A5).
Stop terminal B with Ctrl-C.

A6, the code never reaches the log: fetch `nova.log` again (section 2, L6)
and search it for each code you typed; expect no output:

```powershell
Select-String -Path nova.log -SimpleMatch '<a code you typed>'
```

## 7. Clean-up (plan N5 and section 7)

1. Stop NOVA (as in N1) and close terminal A.
2. While NOVA is not running, remove the test pairings and the LAN setting:

   ```powershell
   curl.exe -s "ftp://${Ip}:$Ftp/" -Q "DELE /data/nova/devices.json" -o NUL
   curl.exe -s -T config.original.json "ftp://${Ip}:$Ftp/data/nova/config.json"
   ```

   To remove NOVA completely instead, delete the folder `/data/nova` with the
   activator's FTP (OrbisLink's FTP page or any FTP client); NOVA wrote nothing
   else.
3. N5, if NOVA stays: send the ELF once more and check terminal A says
   `listening on 127.0.0.1:7710` with no LAN warning.
4. On the PC, once the results are written down:

   ```powershell
   Remove-Item nova-watch.json, config.json, config.original.json
   ```

## 8. Anonymise before sharing (plan section 9)

Share only redacted copies. This replaces IPv4 addresses, MAC addresses,
NOVA device and pairing ids, pairing codes, title ids and your Windows user
name in every `.log`, `.txt` and `.jsonl` file of the folder, into `*.redacted.*`:

```powershell
Get-ChildItem *.log, *.txt, *.jsonl | ForEach-Object { (Get-Content $_ -Raw) -replace '\b(\d{1,3}\.){3}\d{1,3}\b', '192.0.2.x' -replace '\b([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}\b', 'xx:xx:xx:xx:xx:xx' -replace '\b([dp])-[0-9a-fA-F]{6,}\b', '$1-xxxx' -replace '(?i)(pairing code[^0-9\r\n]*)\d{6}', '${1}NNNNNN' -replace '\b(CUSA|PPSA|NPXS)\d{5}\b', '$1xxxxx' -replace [regex]::Escape($env:USERNAME), '<user>' | Set-Content ($_.BaseName + '.redacted' + $_.Extension) -Encoding utf8 }
```

Then read every redacted file through before sharing it. The one-liner does
not know client names, console or account names, game names or other text
you typed: replace them by hand. Never share `nova-watch.json`,
`devices.json`, `config.json` with your address in it, screenshots of system
or profile screens, serial numbers or console IDs.

## PS5 variant

**NOVA has never run on a PS5.** Every PS5 step is a first run: a start-up
failure, a missing toast or a different expected line is a finding to record,
not a reason to change anything on the console. The steps are the same as
above, with these values and differences:

```powershell
$Ip     = '192.0.2.21'     # the PS5 on your private LAN
$Loader = 9021             # the activator's ELF loader port, as it documents
$Ftp    = 2121             # the activator's FTP port, as it documents (it differs between PS5 activators)
$Elf    = 'nova-hen-ps5.elf'
$Url    = "ws://${Ip}:7710/nova/v1"
```

| Where | PS5 difference |
|---|---|
| Step 1 | Artifact `nova-hen-ps5-elf` (holds `nova-hen-ps5.elf` and `nova-hen-ps5.elf.sha256`) instead of `nova-hen-ps4-elf`; adjust the two file lists. The two Windows tools are the same files for both consoles. |
| Step 2, loader | Use the network ELF loader the PS5 activator already runs, and only that one (plan 1.2); its port is the one the activator documents. A PS5 has no BIN loader: send the ELF only to the ELF loader. If that loader does not send the payload's output back, every pairing step is **Blocked** (plan 1.2). |
| Step 2, expected | `NOVA runtime ready on platform ps5 (unlisted)`, banner `NOVA Runtime (PS5): Bridge listening on port 7710`. |
| N1, stop | Restart the PS5 and run the activator again, unless it has a function that ends a payload. |
| A13 toast | Never seen on a PS5: record whether it shows and the `pairing toast:` outcome. |
| Never | Send `nova-hen-ps4.elf` to a PS5, or the other way round. |

Fill in a separate results sheet for the PS5 (plan section 8): nothing
carries over from the PS4.
