package guard

// The guard service keeps the Windows kill switch in force while no GUI or core runs: a SYSTEM service holding three tiers of
// WFP filters:
//   A. base, persistent: block-all, loopback, link protocols, LAN, and the core's permits to the DoH resolvers and VPN servers;
//   B. boot-time: block-all, loopback, DHCP, from the TCP/IP driver's start until the BFE loads tier A;
//   C. runtime, a dynamic session of the service: the tun's permits and the API port's inbound permit.
// Only RELEASE over the pipe (the user's "Disconnect") and --unblock remove them; a stop, crash or reboot never does.

import (
	"errors"
	"fmt"
	"log"
	"net"
	"os"
	"path/filepath"
	"runtime"
	"runtime/debug"
	"slices"
	"strings"
	"sync"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/svc"
	svcdebug "golang.org/x/sys/windows/svc/debug"
)

const watchdogInterval = 5 * time.Second

type runtimeTier struct {
	engine     uintptr
	tuns       []tunAdapter
	tunFilters []uint64
	apiFilters []uint64
}

type guardService struct {
	stop     chan struct{}
	stopOnce sync.Once
	wg       sync.WaitGroup
	listener net.Listener

	// mu guards every field below.
	mu sync.Mutex
	// dir is "" when the data folder is unusable; the state then lives in memory only.
	dir   string
	state serviceState
	// stateMod is the state file's modification time as this service last read or wrote it; a newer one was written by
	// --unblock behind the service's back.
	stateMod time.Time
	cfg      *config
	appIDs   []*fwpByteBlob
	skipped  []string
	baseKeys []windows.GUID
	// armErr is the last failed arm of an armed state; the watchdog retries it.
	armErr     error
	lastArmLog time.Time
	rt         runtimeTier
}

// RunService is --guard-service: under the SCM it runs as the service, from a console it runs in the foreground until Ctrl+C.
func RunService() error {
	isService, err := svc.IsWindowsService()
	if err != nil {
		return fmt.Errorf("detect the service environment: %w", err)
	}
	if isService {
		return svc.Run(GuardServiceName, serviceHandler{logToFile: true})
	}
	if !tokenElevated() {
		return errors.New("run --guard-service from an elevated prompt")
	}
	log.SetOutput(os.Stderr)
	return svcdebug.Run(GuardServiceName, serviceHandler{})
}

type serviceHandler struct {
	logToFile bool
}

func (h serviceHandler) Execute(_ []string, requests <-chan svc.ChangeRequest, status chan<- svc.Status) (bool, uint32) {
	const accepted = svc.AcceptStop | svc.AcceptShutdown
	status <- svc.Status{State: svc.StartPending}
	s, err := startGuardService(h.logToFile)
	if err != nil {
		log.Printf("guard service: %v", err)
		// A non-zero exit: the SCM's recovery actions start the service again; the persistent rules stay meanwhile.
		return true, 1
	}
	status <- svc.Status{State: svc.Running, Accepts: accepted}
	for request := range requests {
		switch request.Cmd {
		case svc.Interrogate:
			status <- request.CurrentStatus
		case svc.Stop, svc.Shutdown:
			status <- svc.Status{State: svc.StopPending}
			s.close()
			return false, 0
		}
	}
	s.close()
	return false, 0
}

func startGuardService(logToFile bool) (*guardService, error) {
	s := &guardService{stop: make(chan struct{})}
	dir, err := ensureDataDir()
	if err != nil {
		log.Printf("guard service: %v; the state is kept in memory only", err)
	} else {
		s.dir = dir
		if logToFile {
			openServiceLog(dir)
		}
		if s.state, err = loadState(dir); err != nil {
			log.Printf("guard service: %v; starting disarmed", err)
		}
		s.stateMod, _ = stateModTime(dir)
	}
	log.Printf("guard service: starting, armed=%v", s.state.Armed)
	if err = s.serve(); err != nil {
		return nil, fmt.Errorf("listen on %s: %w", GuardPipeName, err)
	}
	s.wg.Add(2)
	go func() {
		defer s.wg.Done()
		s.watchdog()
	}()
	go func() {
		defer s.wg.Done()
		s.watchTun()
	}()
	return s, nil
}

func (s *guardService) close() {
	s.stopOnce.Do(func() { close(s.stop) })
	if s.listener != nil {
		_ = s.listener.Close()
	}
	s.wg.Wait()
	s.mu.Lock()
	defer s.mu.Unlock()
	// The base tier stays: a stopped service keeps blocking, only without the tun's permits.
	s.closeRuntimeLocked()
	freeAppIDs(s.appIDs)
	s.appIDs = nil
	log.Printf("guard service: stopped")
}

// safely runs fn and logs a panic instead of letting it end the service; the rules stay either way.
func safely(name string, fn func()) {
	defer func() {
		if r := recover(); r != nil {
			log.Printf("guard service: panic in %s: %v\n%s", name, r, debug.Stack())
		}
	}()
	fn()
}

func (s *guardService) watchdog() {
	ticker := time.NewTicker(watchdogInterval)
	defer ticker.Stop()
	for {
		safely("watchdog", s.tick)
		select {
		case <-s.stop:
			return
		case <-ticker.C:
		}
	}
}

func (s *guardService) watchTun() {
	watchInterfaces(s.stop, watchdogInterval, func() {
		safely("interface check", func() {
			s.mu.Lock()
			defer s.mu.Unlock()
			s.refreshTunLocked()
		})
	})
}

// tick follows a state file --unblock disarmed, re-arms a pending state, reinstalls missing base filters instead of giving up
// and reopens a dead runtime session.
func (s *guardService) tick() {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.followStateFileLocked()
	if !s.state.Armed {
		return
	}
	if s.cfg == nil || s.armErr != nil {
		if err := s.armLocked(s.state.Config); err != nil {
			s.armErr = err
			if time.Since(s.lastArmLog) > time.Minute {
				s.lastArmLog = time.Now()
				log.Printf("guard service: arming failed, retrying: %v", err)
			}
			return
		}
		log.Printf("guard service: armed")
		return
	}
	if err := s.verifyBaseLocked(); err != nil {
		log.Printf("guard service: %v", err)
	}
	if s.rt.engine != 0 && !s.runtimeAliveLocked() {
		log.Printf("guard service: the runtime session is gone (BFE restart or tampering), reopening it")
		s.closeRuntimeLocked()
	}
	s.ensureRuntimeLocked()
}

// followStateFileLocked honors a state file rewritten behind the service's back: --unblock saves it disarmed when it could
// neither reach nor stop this service, and no later tick may put the block back.
func (s *guardService) followStateFileLocked() {
	if s.dir == "" || !s.state.Armed {
		return
	}
	mod, err := stateModTime(s.dir)
	if err != nil || !mod.After(s.stateMod) {
		return
	}
	s.stateMod = mod
	saved, err := loadState(s.dir)
	if err != nil || saved.Armed {
		return
	}
	log.Printf("guard service: the saved state was disarmed outside the service (--unblock); releasing the block")
	if err = s.releaseLocked(); err != nil {
		log.Printf("guard service: release: %v", err)
	}
}

// armLocked installs the base tier for raw, then the boot-time tier as asked, then reopens the runtime tier.
func (s *guardService) armLocked(raw Config) error {
	cfg, err := normalizeConfig(raw)
	if err != nil {
		return err
	}
	// Never the configuration's extra_paths: a pipe client must not widen the core's permits to programs of its choosing.
	appIDs, skipped, err := resolveAppIDs(serviceCoreImages())
	if err != nil {
		freeAppIDs(appIDs)
		return err
	}
	keys, err := installBaseTier(cfg, appIDs, s.runtimeIDsLocked())
	if err != nil {
		freeAppIDs(appIDs)
		return err
	}
	previousTun, previousAPI, hadConfig := "", uint16(0), s.cfg != nil
	if hadConfig {
		previousTun, previousAPI = s.cfg.TunName, s.cfg.APIPort
	}
	freeAppIDs(s.appIDs)
	s.appIDs, s.skipped, s.cfg, s.baseKeys, s.armErr = appIDs, skipped, cfg, keys, nil
	for _, path := range skipped {
		log.Printf("guard service: cannot permit %s", path)
	}
	if cfg.BootTime {
		if err = installBootTimeTier(); err != nil {
			log.Printf("guard service: boot-time block not installed: %v", err)
		}
	} else if err = removeBootTimeTier(); err != nil {
		log.Printf("guard service: %v", err)
	}
	// The runtime tier survives a re-arm (no gap in the tun's permits) unless the tun's name or the API port changed.
	if !hadConfig || previousTun != cfg.TunName || previousAPI != cfg.APIPort {
		s.closeRuntimeLocked()
	}
	s.ensureRuntimeLocked()
	return nil
}

func (s *guardService) runtimeIDsLocked() map[uint64]bool {
	ids := make(map[uint64]bool)
	for _, id := range slices.Concat(s.rt.tunFilters, s.rt.apiFilters) {
		ids[id] = true
	}
	return ids
}

func (s *guardService) verifyBaseLocked() error {
	engine, err := openEngine(ProductName+" guard check", false)
	if err != nil {
		return fmt.Errorf("check the base rules: %w", err)
	}
	missing, err := missingFilters(engine, s.baseKeys)
	_ = fwpmEngineClose0(engine)
	if err != nil {
		return fmt.Errorf("check the base rules: %w", err)
	}
	if len(missing) == 0 {
		return nil
	}
	log.Printf("guard service: %d base rules are missing (%s), reinstalling", len(missing), tamperedMessage)
	keys, err := installBaseTier(s.cfg, s.appIDs, s.runtimeIDsLocked())
	if err != nil {
		s.armErr = err
		return fmt.Errorf("reinstall the base rules: %w", err)
	}
	s.baseKeys = keys
	return nil
}

func (s *guardService) releaseLocked() error {
	s.state.Armed = false
	s.saveLocked()
	s.closeRuntimeLocked()
	freeAppIDs(s.appIDs)
	s.appIDs, s.skipped, s.cfg, s.baseKeys, s.armErr = nil, nil, nil, nil, nil
	engine, err := openEngine(ProductName+" guard release", false)
	if err != nil {
		return err
	}
	defer fwpmEngineClose0(engine)
	return removeAllPersistent(engine)
}

func (s *guardService) saveLocked() {
	if s.dir == "" {
		return
	}
	if err := saveState(s.dir, s.state); err != nil {
		log.Printf("guard service: %v", err)
	}
	// So its own write is never taken for --unblock's.
	if mod, err := stateModTime(s.dir); err == nil {
		s.stateMod = mod
	}
}

func (s *guardService) ensureRuntimeLocked() {
	if s.cfg == nil {
		return
	}
	if s.rt.engine == 0 {
		engine, err := openEngine(ProductName+" guard runtime", true)
		if err != nil {
			log.Printf("guard service: open the runtime session: %v", err)
			return
		}
		s.rt = runtimeTier{engine: engine}
		if err = s.installAPILocked(); err != nil {
			log.Printf("guard service: %v", err)
		}
	}
	s.refreshTunLocked()
}

// installAPILocked permits inbound connections to the API's port in the runtime tier: unlike the base tier it ends with the
// service, so a stopped service or a reboot leaves no inbound permit behind.
func (s *guardService) installAPILocked() error {
	rules := apiRules(s.cfg)
	if len(rules) == 0 {
		return nil
	}
	var ids []uint64
	err := wfpTransaction(s.rt.engine, func() error {
		installed, err := installRules(s.rt.engine, rules, runtimeTarget())
		ids = filterIDs(installed)
		return err
	})
	if err != nil {
		return fmt.Errorf("permit the API port: %w", err)
	}
	s.rt.apiFilters = ids
	return nil
}

// Closing the dynamic session makes the BFE delete the runtime tier's filters.
func (s *guardService) closeRuntimeLocked() {
	if s.rt.engine != 0 {
		if err := fwpmEngineClose0(s.rt.engine); err != nil {
			log.Printf("guard service: close the runtime session: %v", err)
		}
	}
	s.rt = runtimeTier{}
}

func (s *guardService) runtimeAliveLocked() bool {
	if err := fwpmTransactionBegin0(s.rt.engine); err != nil {
		return false
	}
	_ = fwpmTransactionAbort0(s.rt.engine)
	for _, id := range slices.Concat(s.rt.tunFilters, s.rt.apiFilters) {
		var filter *fwpmFilter0
		if err := fwpmFilterGetById0(s.rt.engine, id, &filter); err != nil {
			return false
		}
		fwpmFreeMemory0(unsafe.Pointer(&filter))
	}
	return true
}

func (s *guardService) refreshTunLocked() {
	if s.cfg == nil || s.cfg.TunName == "" || s.rt.engine == 0 {
		return
	}
	tuns, err := findTuns(s.cfg.TunName)
	if err != nil {
		log.Printf("guard service: %v", err)
		return
	}
	if slices.Equal(tuns, s.rt.tuns) {
		return
	}
	var pin runtime.Pinner
	defer pin.Unpin()
	var ids []uint64
	err = wfpTransaction(s.rt.engine, func() error {
		installed, err := installRules(s.rt.engine, tunRules(tuns, &pin), runtimeTarget())
		if err != nil {
			return err
		}
		ids = filterIDs(installed)
		for _, id := range s.rt.tunFilters {
			if err = fwpmFilterDeleteById0(s.rt.engine, id); err != nil {
				return fmt.Errorf("delete filter %d: %w", id, err)
			}
		}
		return nil
	})
	if err != nil {
		log.Printf("guard service: update the tun permits: %v", err)
		return
	}
	s.rt.tuns, s.rt.tunFilters = tuns, ids
	logTuns(s.cfg.TunName, tuns)
}

// serviceCoreImages are the core executables the service permits besides itself: the core of the default all-users install
// folder and the core elevation grants' protected copies. Every one sits under Program Files, where only administrators
// write, and nothing a pipe client sends can add to them.
func serviceCoreImages() []string {
	self, err := os.Executable()
	if err != nil {
		return nil
	}
	name := filepath.Base(self)
	var candidates []string
	for _, folder := range []*windows.KNOWNFOLDERID{windows.FOLDERID_ProgramFiles, windows.FOLDERID_ProgramFilesX86} {
		base, err := windows.KnownFolderPath(folder, 0)
		if err != nil || base == "" {
			continue
		}
		candidates = append(candidates, filepath.Join(base, ProductName, name))
		// The grants' copies, <Program Files>\<ProductName> Core\<key>\<core>.exe (src/sys/windows/CoreElevation.cpp).
		if matches, err := filepath.Glob(filepath.Join(base, ProductName+" Core", "*", name)); err == nil {
			candidates = append(candidates, matches...)
		}
	}
	var images []string
	for _, path := range candidates {
		if strings.EqualFold(path, self) || slices.ContainsFunc(images, func(known string) bool { return strings.EqualFold(known, path) }) {
			continue
		}
		if info, err := os.Lstat(path); err != nil || !info.Mode().IsRegular() || checkProtectedLocation(path) != nil {
			continue
		}
		images = append(images, path)
	}
	return images
}

// installBaseTier replaces the persistent base tier in one transaction, so no instant passes without a block. Filters whose
// IDs are in keep (the runtime tier's) and boot-time ones are left alone.
func installBaseTier(cfg *config, appIDs []*fwpByteBlob, keep map[uint64]bool) ([]windows.GUID, error) {
	engine, err := openEngine(ProductName+" guard", false)
	if err != nil {
		return nil, err
	}
	defer fwpmEngineClose0(engine)
	if err = ensurePersistentObjects(engine); err != nil {
		return nil, err
	}
	owned, err := enumerateOwnedFilters(engine, nil, false)
	if err != nil {
		return nil, err
	}
	var pin runtime.Pinner
	defer pin.Unpin()
	rules := append(baseRules(cfg, appIDs, &pin, true), blockRules()...)
	var installed []installedFilter
	err = wfpTransaction(engine, func() error {
		for _, filter := range owned {
			if keep[filter.id] || filter.flags&fwpmFilterFlagBoottime != 0 {
				continue
			}
			key := filter.key
			if err := fwpmFilterDeleteByKey0(engine, &key); err != nil && !isWFPNotFound(err) {
				return fmt.Errorf("delete filter %q: %w", filter.name, err)
			}
		}
		var err error
		installed, err = installRules(engine, rules, persistentTarget())
		return err
	})
	if err != nil {
		return nil, fmt.Errorf("install the persistent kill switch rules: %w", err)
	}
	return filterKeys(installed), nil
}

// installBootTimeTier replaces the boot-time tier; its deletes run outside the transaction because a missing key is normal.
func installBootTimeTier() error {
	engine, err := openEngine(ProductName+" guard boot", false)
	if err != nil {
		return err
	}
	defer fwpmEngineClose0(engine)
	if err = deleteKeys(engine, bootTimeKeys()); err != nil {
		return err
	}
	return wfpTransaction(engine, func() error {
		_, err := installRules(engine, bootTimeRules(), bootTimeTarget())
		return err
	})
}

func removeBootTimeTier() error {
	engine, err := openEngine(ProductName+" guard boot", false)
	if err != nil {
		return err
	}
	defer fwpmEngineClose0(engine)
	return deleteKeys(engine, bootTimeKeys())
}

func deleteKeys(engine uintptr, keys []windows.GUID) error {
	for _, key := range keys {
		if err := fwpmFilterDeleteByKey0(engine, &key); err != nil && !isWFPNotFound(err) {
			return fmt.Errorf("delete filter %v: %w", key, err)
		}
	}
	return nil
}
