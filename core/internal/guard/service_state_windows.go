package guard

import (
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"net/netip"
	"os"
	"path/filepath"
	"strings"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
)

const (
	stateFileName  = "guard-state.json"
	serviceLogName = "guard-service.log"
	stateVersion   = 1
	maxServiceLog  = 4 << 20

	// SYSTEM and Administrators only; the folder's ACL is reset to this even when it already existed.
	dataDirSDDL = "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"
)

// serviceState is what the service keeps across restarts in %ProgramData%\<product>\guard-state.json.
type serviceState struct {
	Version int    `json:"version"`
	Armed   bool   `json:"armed"`
	Config  Config `json:"config"`
}

// cleanVPNIPs keeps the valid unicast addresses of values in order, unique and at most maxVPNIPs; invalid entries are dropped.
// Every command replaces the saved list with its result rather than adding to it, so the list never grows.
func cleanVPNIPs(values []string) []string {
	var cleaned []string
	seen := make(map[netip.Addr]bool)
	for _, value := range values {
		addr, err := netip.ParseAddr(strings.TrimSpace(value))
		if err != nil {
			continue
		}
		addr = addr.Unmap().WithZone("")
		if !addr.IsGlobalUnicast() || seen[addr] {
			continue
		}
		seen[addr] = true
		cleaned = append(cleaned, addr.String())
		if len(cleaned) == maxVPNIPs {
			break
		}
	}
	return cleaned
}

// stateModTime is the saved state's modification time.
func stateModTime(dir string) (time.Time, error) {
	info, err := os.Stat(filepath.Join(dir, stateFileName))
	if err != nil {
		return time.Time{}, err
	}
	return info.ModTime(), nil
}

func dataDirPath() (string, error) {
	base, err := windows.KnownFolderPath(windows.FOLDERID_ProgramData, 0)
	if err != nil {
		return "", fmt.Errorf("locate ProgramData: %w", err)
	}
	return filepath.Join(base, guardDataDir), nil
}

// ensureDataDir creates the service's folder, refuses one a user planted, and resets its ACL to SYSTEM and Administrators.
func ensureDataDir() (string, error) {
	dir, err := dataDirPath()
	if err != nil {
		return "", err
	}
	sd, err := windows.SecurityDescriptorFromString(dataDirSDDL)
	if err != nil {
		return "", fmt.Errorf("build the data folder ACL: %w", err)
	}
	path, err := windows.UTF16PtrFromString(dir)
	if err != nil {
		return "", err
	}
	attributes := windows.SecurityAttributes{SecurityDescriptor: sd}
	attributes.Length = uint32(unsafe.Sizeof(attributes))
	if err = windows.CreateDirectory(path, &attributes); err != nil && !errors.Is(err, windows.ERROR_ALREADY_EXISTS) {
		return "", fmt.Errorf("create %s: %w", dir, err)
	}
	if err = checkTrustedOwner(dir); err != nil {
		return "", err
	}
	dacl, _, err := sd.DACL()
	if err != nil {
		return "", fmt.Errorf("build the data folder ACL: %w", err)
	}
	if err = windows.SetNamedSecurityInfo(dir, windows.SE_FILE_OBJECT,
		windows.DACL_SECURITY_INFORMATION|windows.PROTECTED_DACL_SECURITY_INFORMATION, nil, nil, dacl, nil); err != nil {
		return "", fmt.Errorf("protect %s: %w", dir, err)
	}
	return dir, nil
}

// checkTrustedOwner: users may create folders in ProgramData, and an owner keeps the right to rewrite its ACL.
func checkTrustedOwner(path string) error {
	sd, err := windows.GetNamedSecurityInfo(path, windows.SE_FILE_OBJECT, windows.OWNER_SECURITY_INFORMATION)
	if err != nil {
		return fmt.Errorf("read the owner of %s: %w", path, err)
	}
	owner, _, err := sd.Owner()
	if err != nil {
		return fmt.Errorf("read the owner of %s: %w", path, err)
	}
	if owner == nil || !(owner.IsWellKnown(windows.WinLocalSystemSid) || owner.IsWellKnown(windows.WinBuiltinAdministratorsSid)) {
		return fmt.Errorf("%s is not owned by SYSTEM or Administrators; refusing to use it", path)
	}
	return nil
}

func loadState(dir string) (serviceState, error) {
	state := serviceState{Version: stateVersion}
	data, err := os.ReadFile(filepath.Join(dir, stateFileName))
	if errors.Is(err, os.ErrNotExist) {
		return state, nil
	}
	if err != nil {
		return state, fmt.Errorf("read the saved state: %w", err)
	}
	if err = json.Unmarshal(data, &state); err != nil {
		return serviceState{Version: stateVersion}, fmt.Errorf("parse the saved state: %w", err)
	}
	return state, nil
}

// saveState writes a temporary file and renames it over the state, so a crash leaves the old or the new state, never half.
func saveState(dir string, state serviceState) error {
	state.Version = stateVersion
	data, err := json.MarshalIndent(state, "", "  ")
	if err != nil {
		return fmt.Errorf("encode the state: %w", err)
	}
	target := filepath.Join(dir, stateFileName)
	temp := target + ".tmp"
	file, err := os.OpenFile(temp, os.O_WRONLY|os.O_CREATE|os.O_TRUNC, 0o600)
	if err != nil {
		return fmt.Errorf("save the state: %w", err)
	}
	_, err = file.Write(data)
	if err == nil {
		err = file.Sync()
	}
	if closeErr := file.Close(); err == nil {
		err = closeErr
	}
	if err == nil {
		err = os.Rename(temp, target)
	}
	if err != nil {
		_ = os.Remove(temp)
		return fmt.Errorf("save the state: %w", err)
	}
	return nil
}

// markStateDisarmed is --unblock's: a service that restarts after it must not put the block back.
func markStateDisarmed() {
	dir, err := dataDirPath()
	if err != nil {
		return
	}
	if _, err = os.Stat(dir); err != nil {
		return
	}
	if err = checkTrustedOwner(dir); err != nil {
		log.Printf("guard: %v", err)
		return
	}
	state, err := loadState(dir)
	if err != nil || !state.Armed {
		return
	}
	state.Armed = false
	if err = saveState(dir, state); err != nil {
		log.Printf("guard: %v", err)
	}
}

func openServiceLog(dir string) {
	path := filepath.Join(dir, serviceLogName)
	if info, err := os.Stat(path); err == nil && info.Size() > maxServiceLog {
		_ = os.Rename(path, path+".1")
	}
	file, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0o600)
	if err != nil {
		return
	}
	log.SetOutput(file)
	log.SetFlags(log.LstdFlags | log.Lmicroseconds)
}
