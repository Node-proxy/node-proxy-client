package guard

import (
	"crypto/sha1"
	"encoding/binary"
	"errors"
	"fmt"
	"log"
	"slices"
	"strings"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
)

// Product identity. These GUIDs name the guard service's WFP provider and sublayer and seed its filter keys on every machine
// and in every version: --unblock and the uninstaller find leftovers by them, so they must never change once released.
var (
	persistentProviderKey = windows.GUID{Data1: 0x6b1f3c2e, Data2: 0x9a47, Data3: 0x4d8b, Data4: [8]byte{0xa3, 0x5e, 0x21, 0xc4, 0x7f, 0x90, 0x0d, 0x58}}
	persistentSublayerKey = windows.GUID{Data1: 0xd24e7a91, Data2: 0x3c05, Data3: 0x4f6a, Data4: [8]byte{0x8e, 0x1b, 0x59, 0x2a, 0xc6, 0x73, 0xe4, 0x0f}}
	filterKeyNamespace    = windows.GUID{Data1: 0x1f8a9c64, Data2: 0x7e23, Data3: 0x4b51, Data4: [8]byte{0x9d, 0x06, 0xb8, 0x4f, 0x2e, 0x91, 0xa7, 0x3c}}
)

// Filter key tiers; part of the deterministic key, so renaming one orphans its filters from verification (not from --unblock).
const (
	tierBase     = "base"
	tierBootTime = "boot"
)

const (
	fwpmProviderFlagPersistent = 0x00000001
	fwpmSublayerFlagPersistent = 0x00000001
	fwpmFilterFlagPersistent   = 0x00000001
	fwpmFilterFlagBoottime     = 0x00000002

	// FWP_FILTER_ENUM_TYPE and FWP_FILTER_ENUM_FLAG_* (fwptypes.h).
	fwpFilterEnumOverlapping         = 1
	fwpFilterEnumFlagIncludeBoottime = 0x00000008
	fwpFilterEnumFlagIncludeDisabled = 0x00000010
	fwpActionMaskAll                 = 0xFFFFFFFF

	filterEnumBatch = 256
)

// FWP_E_* (winerror.h).
const (
	fwpEFilterNotFound   = windows.Errno(0x80320003)
	fwpEProviderNotFound = windows.Errno(0x80320005)
	fwpESublayerNotFound = windows.Errno(0x80320007)
	fwpENotFound         = windows.Errno(0x80320008)
	fwpEAlreadyExists    = windows.Errno(0x80320009)
	fwpEInUse            = windows.Errno(0x8032000A)
)

// FWPM_FILTER_ENUM_TEMPLATE0. Go's natural alignment matches C on 386 and amd64/arm64: pointers 8-align after the UINT32 pairs.
type fwpmFilterEnumTemplate0 struct {
	providerKey             *windows.GUID
	layerKey                windows.GUID
	enumType                uint32
	flags                   uint32
	providerContextTemplate uintptr
	numFilterConditions     uint32
	filterCondition         *fwpmFilterCondition0
	actionMask              uint32
	calloutKey              *windows.GUID
}

var (
	procFwpmFilterDeleteByKey0       = modfwpuclnt.NewProc("FwpmFilterDeleteByKey0")
	procFwpmFilterGetByKey0          = modfwpuclnt.NewProc("FwpmFilterGetByKey0")
	procFwpmSubLayerDeleteByKey0     = modfwpuclnt.NewProc("FwpmSubLayerDeleteByKey0")
	procFwpmProviderDeleteByKey0     = modfwpuclnt.NewProc("FwpmProviderDeleteByKey0")
	procFwpmFilterCreateEnumHandle0  = modfwpuclnt.NewProc("FwpmFilterCreateEnumHandle0")
	procFwpmFilterEnum0              = modfwpuclnt.NewProc("FwpmFilterEnum0")
	procFwpmFilterDestroyEnumHandle0 = modfwpuclnt.NewProc("FwpmFilterDestroyEnumHandle0")
	// FwpmFreeMemory0 is declared in wfp_windows.go.
)

func fwpmFilterDeleteByKey0(engine uintptr, key *windows.GUID) error {
	r1, _, _ := syscall.SyscallN(procFwpmFilterDeleteByKey0.Addr(), engine, uintptr(unsafe.Pointer(key)))
	return wfpError(r1)
}

func fwpmFilterGetByKey0(engine uintptr, key *windows.GUID, filter **fwpmFilter0) error {
	r1, _, _ := syscall.SyscallN(procFwpmFilterGetByKey0.Addr(), engine, uintptr(unsafe.Pointer(key)), uintptr(unsafe.Pointer(filter)))
	return wfpError(r1)
}

func fwpmSubLayerDeleteByKey0(engine uintptr, key *windows.GUID) error {
	r1, _, _ := syscall.SyscallN(procFwpmSubLayerDeleteByKey0.Addr(), engine, uintptr(unsafe.Pointer(key)))
	return wfpError(r1)
}

func fwpmProviderDeleteByKey0(engine uintptr, key *windows.GUID) error {
	r1, _, _ := syscall.SyscallN(procFwpmProviderDeleteByKey0.Addr(), engine, uintptr(unsafe.Pointer(key)))
	return wfpError(r1)
}

func fwpmFilterCreateEnumHandle0(engine uintptr, template *fwpmFilterEnumTemplate0, enumHandle *uintptr) error {
	r1, _, _ := syscall.SyscallN(procFwpmFilterCreateEnumHandle0.Addr(), engine, uintptr(unsafe.Pointer(template)), uintptr(unsafe.Pointer(enumHandle)))
	return wfpError(r1)
}

func fwpmFilterEnum0(engine, enumHandle uintptr, requested uint32, entries ***fwpmFilter0, returned *uint32) error {
	r1, _, _ := syscall.SyscallN(procFwpmFilterEnum0.Addr(), engine, enumHandle, uintptr(requested),
		uintptr(unsafe.Pointer(entries)), uintptr(unsafe.Pointer(returned)))
	return wfpError(r1)
}

func fwpmFilterDestroyEnumHandle0(engine, enumHandle uintptr) error {
	r1, _, _ := syscall.SyscallN(procFwpmFilterDestroyEnumHandle0.Addr(), engine, enumHandle)
	return wfpError(r1)
}

func isWFPNotFound(err error) bool {
	return errors.Is(err, fwpEFilterNotFound) || errors.Is(err, fwpENotFound) || errors.Is(err, fwpEProviderNotFound) ||
		errors.Is(err, fwpESublayerNotFound)
}

// persistentNamePrefix starts the display name of the guard service's base and runtime filters. It is the legacy --guard's
// prefix too, so it never marks a filter as the service's: those carry persistentProviderKey.
var persistentNamePrefix = ProductName + ": "

// bootTimeNamePrefix starts the display name of the boot-time filters, which carry no provider; distinct from every other
// prefix of the product, so matching it never takes the legacy --guard's dynamic filters.
var bootTimeNamePrefix = ProductName + " boot-time: "

// persistentTarget adds the service's base tier: fixed provider and sublayer, persistent and keyed filters.
func persistentTarget() *wfpTarget {
	return &wfpTarget{
		provider:    &persistentProviderKey,
		sublayer:    persistentSublayerKey,
		filterFlags: fwpmFilterFlagPersistent,
		keyTier:     tierBase,
		namePrefix:  persistentNamePrefix,
	}
}

// bootTimeTarget: boot-time filters may reference only built-in objects, so they carry no provider and go to the default
// sublayer (FWPM_SUBLAYER_UNIVERSAL); --unblock finds them by their deterministic keys and their own name prefix.
func bootTimeTarget() *wfpTarget {
	return &wfpTarget{
		filterFlags: fwpmFilterFlagBoottime,
		keyTier:     tierBootTime,
		namePrefix:  bootTimeNamePrefix,
	}
}

// runtimeTarget adds the service's dynamic tier into the persistent sublayer, so its permits outrank the base tier's block.
func runtimeTarget() *wfpTarget {
	return &wfpTarget{
		provider:   &persistentProviderKey,
		sublayer:   persistentSublayerKey,
		namePrefix: persistentNamePrefix,
	}
}

// filterKey is a UUIDv5-style key: SHA-1 over the namespace, the tier, the rule name, the layer and the rule's ordinal among
// rules of that name in that layer, so the same ruleset always gets the same keys.
func filterKey(tier, name string, layer windows.GUID, ordinal int) windows.GUID {
	h := sha1.New()
	h.Write(guidBytes(filterKeyNamespace))
	fmt.Fprintf(h, "%s|%s|%s|%d", tier, name, layer.String(), ordinal)
	sum := h.Sum(nil)
	sum[6] = sum[6]&0x0f | 0x50
	sum[8] = sum[8]&0x3f | 0x80
	return windows.GUID{
		Data1: binary.BigEndian.Uint32(sum[0:4]),
		Data2: binary.BigEndian.Uint16(sum[4:6]),
		Data3: binary.BigEndian.Uint16(sum[6:8]),
		Data4: [8]byte(sum[8:16]),
	}
}

func guidBytes(g windows.GUID) []byte {
	b := make([]byte, 16)
	binary.BigEndian.PutUint32(b[0:4], g.Data1)
	binary.BigEndian.PutUint16(b[4:6], g.Data2)
	binary.BigEndian.PutUint16(b[6:8], g.Data3)
	copy(b[8:], g.Data4[:])
	return b
}

// ruleKeys are the keys installRules gives rules under a keyed target, without installing anything.
func ruleKeys(tier string, rules []wfpRule) []windows.GUID {
	var keys []windows.GUID
	ordinals := make(map[string]int)
	for _, rule := range rules {
		for _, layer := range rule.layers {
			tag := rule.name + "|" + layer.String()
			keys = append(keys, filterKey(tier, rule.name, layer, ordinals[tag]))
			ordinals[tag]++
		}
	}
	return keys
}

// ensurePersistentObjects adds the provider and the sublayer unless they exist. Not inside a transaction: an
// FWP_E_ALREADY_EXISTS there could leave the transaction unusable.
func ensurePersistentObjects(engine uintptr) error {
	provider := fwpmProvider0{
		providerKey: persistentProviderKey,
		displayData: displayData(ProductName),
		flags:       fwpmProviderFlagPersistent,
	}
	if err := fwpmProviderAdd0(engine, &provider); err != nil && !errors.Is(err, fwpEAlreadyExists) {
		return fmt.Errorf("add provider: %w", err)
	}
	sublayer := fwpmSublayer0{
		subLayerKey: persistentSublayerKey,
		displayData: displayData(ProductName + " kill switch"),
		flags:       fwpmSublayerFlagPersistent,
		providerKey: &persistentProviderKey,
		weight:      0xFFFF,
	}
	if err := fwpmSubLayerAdd0(engine, &sublayer); err != nil && !errors.Is(err, fwpEAlreadyExists) {
		return fmt.Errorf("add sublayer: %w", err)
	}
	return nil
}

type ownedFilter struct {
	key   windows.GUID
	id    uint64
	flags uint32
	name  string
}

// enumerateOwnedFilters lists every filter in the layers the guard uses that belongs to the guard service: under its provider,
// with one of the known keys, or a boot-time filter named with the boot-time prefix. Never by the shared display-name prefix:
// that would take the legacy --guard's dynamic filters too. includeBootTime asks the BFE for boot-time filters too.
func enumerateOwnedFilters(engine uintptr, known map[windows.GUID]bool, includeBootTime bool) ([]ownedFilter, error) {
	var owned []ownedFilter
	seen := make(map[windows.GUID]bool)
	flags := uint32(fwpFilterEnumFlagIncludeDisabled)
	if includeBootTime {
		flags |= fwpFilterEnumFlagIncludeBoottime
	}
	for _, layer := range slices.Concat(aleLayers, forwardLayers) {
		template := fwpmFilterEnumTemplate0{
			layerKey:   layer,
			enumType:   fwpFilterEnumOverlapping,
			flags:      flags,
			actionMask: fwpActionMaskAll,
		}
		var handle uintptr
		if err := fwpmFilterCreateEnumHandle0(engine, &template, &handle); err != nil {
			return nil, fmt.Errorf("enumerate filters of layer %v: %w", layer, err)
		}
		err := func() error {
			defer func() { _ = fwpmFilterDestroyEnumHandle0(engine, handle) }()
			for {
				var entries **fwpmFilter0
				var returned uint32
				if err := fwpmFilterEnum0(engine, handle, filterEnumBatch, &entries, &returned); err != nil {
					return fmt.Errorf("enumerate filters of layer %v: %w", layer, err)
				}
				if entries != nil {
					for _, filter := range unsafe.Slice(entries, returned) {
						if filter == nil || seen[filter.filterKey] {
							continue
						}
						name := ""
						if filter.displayData.name != nil {
							name = windows.UTF16PtrToString(filter.displayData.name)
						}
						ours := known[filter.filterKey] || strings.HasPrefix(name, bootTimeNamePrefix) ||
							(filter.providerKey != nil && *filter.providerKey == persistentProviderKey)
						if ours {
							seen[filter.filterKey] = true
							owned = append(owned, ownedFilter{key: filter.filterKey, id: filter.filterID, flags: filter.flags, name: name})
						}
					}
					fwpmFreeMemory0(unsafe.Pointer(&entries))
				}
				if returned < filterEnumBatch {
					return nil
				}
			}
		}()
		if err != nil {
			return nil, err
		}
	}
	return owned, nil
}

// bootTimeKeys are the keys of every boot-time filter any version of the service adds; --unblock deletes them by key even
// when the BFE does not enumerate boot-time filters.
func bootTimeKeys() []windows.GUID {
	return ruleKeys(tierBootTime, bootTimeRules())
}

// removeAllPersistent deletes every filter the product owns (base, boot-time and the service's runtime ones), then its
// sublayer and provider. It goes on past errors and reports the first one.
func removeAllPersistent(engine uintptr) error {
	known := make(map[windows.GUID]bool)
	for _, key := range bootTimeKeys() {
		known[key] = true
	}
	var first error
	note := func(err error) {
		if err != nil && first == nil {
			first = err
		}
	}
	owned, err := enumerateOwnedFilters(engine, known, true)
	if err != nil {
		log.Printf("guard: %v; enumerating without boot-time filters", err)
		owned, err = enumerateOwnedFilters(engine, known, false)
		note(err)
	}
	deleted := make(map[windows.GUID]bool)
	for _, filter := range owned {
		key := filter.key
		if err := fwpmFilterDeleteByKey0(engine, &key); err != nil && !isWFPNotFound(err) {
			note(fmt.Errorf("delete filter %q %v: %w", filter.name, key, err))
			continue
		}
		deleted[key] = true
	}
	for key := range known {
		if deleted[key] {
			continue
		}
		if err := fwpmFilterDeleteByKey0(engine, &key); err != nil && !isWFPNotFound(err) {
			note(fmt.Errorf("delete boot-time filter %v: %w", key, err))
		}
	}
	sublayer := persistentSublayerKey
	if err := fwpmSubLayerDeleteByKey0(engine, &sublayer); err != nil && !isWFPNotFound(err) {
		if errors.Is(err, fwpEInUse) {
			err = fmt.Errorf("%w (another session still holds filters in it)", err)
		}
		note(fmt.Errorf("delete sublayer: %w", err))
	}
	provider := persistentProviderKey
	if err := fwpmProviderDeleteByKey0(engine, &provider); err != nil && !isWFPNotFound(err) {
		note(fmt.Errorf("delete provider: %w", err))
	}
	return first
}

// missingFilters returns the keys of keys that the BFE no longer has.
func missingFilters(engine uintptr, keys []windows.GUID) ([]windows.GUID, error) {
	var missing []windows.GUID
	for _, key := range keys {
		var filter *fwpmFilter0
		err := fwpmFilterGetByKey0(engine, &key, &filter)
		if err == nil {
			fwpmFreeMemory0(unsafe.Pointer(&filter))
			continue
		}
		if isWFPNotFound(err) {
			missing = append(missing, key)
			continue
		}
		return nil, fmt.Errorf("look up filter %v: %w", key, err)
	}
	return missing, nil
}
