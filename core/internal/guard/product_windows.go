package guard

// The guard service's names, in one place. The GUI repeats GuardServiceName and the pipe name in src/sys/KillSwitch.cpp
// (kGuardServiceName); the installer and the uninstall helper reach the service only through the core's CLI verbs.
const (
	ProductName             = "Node Proxy Client"
	GuardServiceName        = "NodeProxyGuard"
	GuardServiceDisplayName = "Node Proxy Client Guard"
	GuardServiceDescription = "Keeps the Node Proxy Client kill switch in force across crashes and reboots; removing it does not lift the block, run the core with --unblock."
	// GuardPipeName is the service's command pipe.
	GuardPipeName = `\\.\pipe\` + GuardServiceName
	// guardDataDir is the service's folder under %ProgramData%, readable and writable by SYSTEM and Administrators only.
	guardDataDir = ProductName
)
