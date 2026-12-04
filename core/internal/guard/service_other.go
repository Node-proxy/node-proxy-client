//go:build !windows

package guard

import (
	"errors"
	"runtime"
)

// The guard service and its verbs exist on Windows only; elsewhere the kill switch is still the --guard process.
var errNoGuardService = errors.New("the guard service is not supported on " + runtime.GOOS)

func RunService() error { return errNoGuardService }

func InstallService() error { return errNoGuardService }

func UninstallService() error { return errNoGuardService }

func Unblock() error { return errNoGuardService }

// Elevated is true here so --unblock reports errNoGuardService instead of asking for rights.
func Elevated() bool { return true }

func RelaunchElevated([]string) error { return errNoGuardService }
