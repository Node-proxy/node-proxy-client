package guard

import (
	"bufio"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"time"

	"github.com/tailscale/go-winio"
	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/svc"
	"golang.org/x/sys/windows/svc/mgr"
)

// InstallService is --install-guard-service: it registers this executable as the guard service (or points an existing one at
// it), sets restart-on-failure and starts it. The executable must sit under Program Files, where only administrators write.
func InstallService() error {
	if !tokenElevated() {
		return errors.New("installing the guard service needs administrator rights")
	}
	exe, err := os.Executable()
	if err != nil {
		return fmt.Errorf("locate this executable: %w", err)
	}
	if err = checkProtectedLocation(exe); err != nil {
		return err
	}
	manager, err := mgr.Connect()
	if err != nil {
		return fmt.Errorf("connect to the service manager: %w", err)
	}
	defer manager.Disconnect()

	service, err := manager.OpenService(GuardServiceName)
	switch {
	case err == nil:
		// An update: the service may still run an image the grant just set aside, so it restarts on the new one.
		if stopErr := stopService(service, 30*time.Second); stopErr != nil {
			log.Printf("guard: stop the running guard service: %v", stopErr)
		}
		config, configErr := service.Config()
		if configErr != nil {
			service.Close()
			return fmt.Errorf("read the guard service configuration: %w", configErr)
		}
		config.BinaryPathName = syscall.EscapeArg(exe) + " --guard-service"
		config.ServiceType = windows.SERVICE_WIN32_OWN_PROCESS
		config.StartType = mgr.StartAutomatic
		config.DelayedAutoStart = false
		config.ErrorControl = mgr.ErrorNormal
		config.DisplayName = GuardServiceDisplayName
		config.Description = GuardServiceDescription
		config.Dependencies = []string{"BFE"}
		if err = service.UpdateConfig(config); err != nil {
			service.Close()
			return fmt.Errorf("update the guard service: %w", err)
		}
	case errors.Is(err, windows.ERROR_SERVICE_DOES_NOT_EXIST):
		service, err = manager.CreateService(GuardServiceName, exe, mgr.Config{
			ServiceType:  windows.SERVICE_WIN32_OWN_PROCESS,
			StartType:    mgr.StartAutomatic,
			ErrorControl: mgr.ErrorNormal,
			DisplayName:  GuardServiceDisplayName,
			Description:  GuardServiceDescription,
			Dependencies: []string{"BFE"},
		}, "--guard-service")
		if err != nil {
			return fmt.Errorf("create the guard service: %w", err)
		}
	default:
		return fmt.Errorf("open the guard service: %w", err)
	}
	defer service.Close()

	recovery := []mgr.RecoveryAction{
		{Type: mgr.ServiceRestart, Delay: 2 * time.Second},
		{Type: mgr.ServiceRestart, Delay: 5 * time.Second},
		{Type: mgr.ServiceRestart, Delay: 30 * time.Second},
	}
	if err = service.SetRecoveryActions(recovery, 24*60*60); err != nil {
		return fmt.Errorf("set the guard service's recovery actions: %w", err)
	}
	if err = service.SetRecoveryActionsOnNonCrashFailures(true); err != nil {
		log.Printf("guard: restart on non-crash failures: %v", err)
	}
	if err = service.Start(); err != nil && !errors.Is(err, windows.ERROR_SERVICE_ALREADY_RUNNING) {
		return fmt.Errorf("start the guard service: %w", err)
	}
	return waitServiceState(service, svc.Running, 30*time.Second)
}

// UninstallService is --uninstall-guard-service: it stops and deletes the service. The persistent rules stay; --unblock
// removes them.
func UninstallService() error {
	if !tokenElevated() {
		return errors.New("removing the guard service needs administrator rights")
	}
	manager, err := mgr.Connect()
	if err != nil {
		return fmt.Errorf("connect to the service manager: %w", err)
	}
	defer manager.Disconnect()
	service, err := manager.OpenService(GuardServiceName)
	if errors.Is(err, windows.ERROR_SERVICE_DOES_NOT_EXIST) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("open the guard service: %w", err)
	}
	defer service.Close()
	if err = stopService(service, 30*time.Second); err != nil {
		log.Printf("guard: stop the guard service: %v", err)
	}
	if err = service.Delete(); err != nil && !errors.Is(err, windows.ERROR_SERVICE_MARKED_FOR_DELETE) {
		return fmt.Errorf("delete the guard service: %w", err)
	}
	return nil
}

// Unblock is --unblock, the emergency exit: it asks a live service to release (or stops it), saves the state disarmed so a
// restarted service stays open, then deletes every filter, the sublayer and the provider of the product, boot-time included.
// It needs nothing from the service, so it also works when the service is broken or gone, and in safe mode. A service that
// neither released nor stopped may still be running and could put rules back, so that is reported as a failure even when
// every rule was deleted; such a service drops its block once it reads the disarmed state (followStateFileLocked).
func Unblock() error {
	if !tokenElevated() {
		return errors.New("--unblock needs administrator rights")
	}
	var serviceErr error
	if err := requestRelease(5 * time.Second); err != nil {
		log.Printf("guard: the guard service did not release (%v); stopping it", err)
		if stopErr := stopServiceIfInstalled(); stopErr != nil {
			serviceErr = fmt.Errorf("the guard service neither lifted the block (%v) nor stopped (%v), so it may put the block "+
				"back; run --unblock again, or restart Windows in safe mode with networking and run --unblock there", err, stopErr)
		}
	}
	markStateDisarmed()
	engine, err := openEngine(ProductName+" unblock", false)
	if err != nil {
		return errors.Join(serviceErr, err)
	}
	defer fwpmEngineClose0(engine)
	return errors.Join(serviceErr, removeAllPersistent(engine))
}

// Elevated reports whether this process holds administrator rights.
func Elevated() bool { return tokenElevated() }

// RelaunchElevated starts this executable again with args through the UAC prompt and returns without waiting for it.
func RelaunchElevated(args []string) error {
	exe, err := os.Executable()
	if err != nil {
		return fmt.Errorf("locate this executable: %w", err)
	}
	quoted := make([]string, len(args))
	for i, arg := range args {
		quoted[i] = syscall.EscapeArg(arg)
	}
	verb, err := windows.UTF16PtrFromString("runas")
	if err != nil {
		return err
	}
	file, err := windows.UTF16PtrFromString(exe)
	if err != nil {
		return err
	}
	parameters, err := windows.UTF16PtrFromString(strings.Join(quoted, " "))
	if err != nil {
		return err
	}
	return windows.ShellExecute(0, verb, file, parameters, nil, windows.SW_SHOWNORMAL)
}

func requestRelease(timeout time.Duration) error {
	conn, err := winio.DialPipe(GuardPipeName, &timeout)
	if err != nil {
		return err
	}
	defer conn.Close()
	_ = conn.SetDeadline(time.Now().Add(30 * time.Second))
	if _, err = io.WriteString(conn, "RELEASE\n"); err != nil {
		return err
	}
	line, err := bufio.NewReader(conn).ReadString('\n')
	if err != nil {
		return err
	}
	var reply pipeReply
	if err = json.Unmarshal([]byte(line), &reply); err != nil {
		return err
	}
	if !reply.OK {
		return fmt.Errorf("%s: %s", reply.Code, reply.Error)
	}
	return nil
}

// stopServiceIfInstalled stops the guard service; nil when it stopped or is not installed.
func stopServiceIfInstalled() error {
	manager, err := mgr.Connect()
	if err != nil {
		return fmt.Errorf("connect to the service manager: %w", err)
	}
	defer manager.Disconnect()
	service, err := manager.OpenService(GuardServiceName)
	if errors.Is(err, windows.ERROR_SERVICE_DOES_NOT_EXIST) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("open the guard service: %w", err)
	}
	defer service.Close()
	if err = stopService(service, 30*time.Second); err != nil {
		return fmt.Errorf("stop the guard service: %w", err)
	}
	return nil
}

func stopService(service *mgr.Service, timeout time.Duration) error {
	status, err := service.Query()
	if err != nil {
		return err
	}
	if status.State == svc.Stopped {
		return nil
	}
	if status.State != svc.StopPending {
		if _, err = service.Control(svc.Stop); err != nil {
			return fmt.Errorf("send stop: %w", err)
		}
	}
	return waitServiceState(service, svc.Stopped, timeout)
}

func waitServiceState(service *mgr.Service, want svc.State, timeout time.Duration) error {
	deadline := time.Now().Add(timeout)
	for {
		status, err := service.Query()
		if err != nil {
			return err
		}
		if status.State == want {
			return nil
		}
		if want == svc.Running && status.State == svc.Stopped {
			return errors.New("the guard service stopped right after starting; see guard-service.log in ProgramData")
		}
		if time.Now().After(deadline) {
			return fmt.Errorf("the guard service is still in state %d after %v", status.State, timeout)
		}
		time.Sleep(300 * time.Millisecond)
	}
}

// checkProtectedLocation: the service runs as SYSTEM and its app ID is path-based, so its image must stay where only
// administrators can replace it.
func checkProtectedLocation(exe string) error {
	clean := strings.ToLower(filepath.Clean(exe))
	for _, folder := range []*windows.KNOWNFOLDERID{windows.FOLDERID_ProgramFiles, windows.FOLDERID_ProgramFilesX86} {
		base, err := windows.KnownFolderPath(folder, 0)
		if err != nil || base == "" {
			continue
		}
		prefix := strings.ToLower(filepath.Clean(base)) + string(filepath.Separator)
		if strings.HasPrefix(clean, prefix) {
			return nil
		}
	}
	return fmt.Errorf("%s is not under Program Files; install the guard service from the protected copy", exe)
}
