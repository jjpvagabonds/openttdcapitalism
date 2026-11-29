# Process helpers of dev/multiplayer_check.sh (Windows PowerShell 5.1).
#
#   -Start -Exe <program> -Dir <working directory> -Arguments <a>,<b>,...
#       Starts the program with a hidden window (the dedicated server allocates a console window of
#       its own; hidden, it closes with the server) and prints its process id. Windows 11 ignores the
#       timer resolution a process asked for while none of its windows is visible, so the hidden
#       server would sleep in steps of 15.6 ms (its console input poll waits 1 ms per tick) and run
#       at about 70 ticks a second whatever the game speed; the process is exempted from that.
#   -Find -Match <text>
#       Prints the id of every openttd.exe whose command line contains <text>.
#   -Watch -ShellPid <pid> -PidFile <file> -Match <text> -TimeoutSeconds <seconds> -Log <file>
#       The watchdog. Waits until the process <pid> (the check's shell) has ended, then stops every
#       openttd.exe whose id is listed in <file> and whose command line contains <text>; the check's
#       own clean-up empties the file, so this catches a shell that was killed before it could clean
#       up. Should the shell still run after <seconds> (it hangs), the watchdog stops those processes
#       and the shell, and says so in <log>.
param(
	[switch]$Start,
	[string]$Exe,
	[string]$Dir,
	[string[]]$Arguments,
	[switch]$Find,
	[switch]$Watch,
	[int]$ShellPid,
	[string]$PidFile,
	[string]$Match,
	[int]$TimeoutSeconds = 3600,
	[string]$Log
)

function Get-MatchingGame([string]$Text) {
	Get-CimInstance Win32_Process -Filter "Name = 'openttd.exe'" | Where-Object { $_.CommandLine -like "*$Text*" }
}

if ($Start) {
	$process = Start-Process -FilePath $Exe -ArgumentList $Arguments -WorkingDirectory $Dir -WindowStyle Hidden -PassThru
	Add-Type -Namespace MagnateCheck -Name Native -MemberDefinition @'
[StructLayout(LayoutKind.Sequential)]
public struct PowerThrottlingState { public uint Version; public uint ControlMask; public uint StateMask; }
[DllImport("kernel32.dll", SetLastError = true)]
public static extern bool SetProcessInformation(IntPtr process, int informationClass, ref PowerThrottlingState information, int size);
'@
	# ProcessPowerThrottling (4): control PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION (4), state off.
	$state = New-Object MagnateCheck.Native+PowerThrottlingState
	$state.Version = 1
	$state.ControlMask = 4
	$state.StateMask = 0
	[void][MagnateCheck.Native]::SetProcessInformation($process.Handle, 4, [ref]$state, 12)
	$process.Id
	exit 0
}

if ($Find) {
	foreach ($process in Get-MatchingGame $Match) { $process.ProcessId }
	exit 0
}

if ($Watch) {
	$shell = Get-Process -Id $ShellPid -ErrorAction SilentlyContinue
	$hung = $false
	if ($shell -ne $null) { $hung = -not $shell.WaitForExit($TimeoutSeconds * 1000) }
	if (Test-Path -LiteralPath $PidFile) {
		foreach ($id in Get-Content -LiteralPath $PidFile) {
			if ($id -notmatch '^\d+$') { continue }
			$process = Get-CimInstance Win32_Process -Filter "ProcessId = $id AND Name = 'openttd.exe'"
			if ($process -ne $null -and $process.CommandLine -like "*$Match*") {
				Stop-Process -Id $id -Force -ErrorAction SilentlyContinue
			}
		}
	}
	if ($hung) {
		Stop-Process -Id $ShellPid -Force -ErrorAction SilentlyContinue
		if ($Log) { "MULTIPLAYER CHECK FAILED: the check did not end within $TimeoutSeconds seconds; the watchdog stopped it and its games" | Out-File -LiteralPath $Log -Encoding ascii }
	}
	exit 0
}

Write-Error "Use -Start, -Find or -Watch."
exit 1
