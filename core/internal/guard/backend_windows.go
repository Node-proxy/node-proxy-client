package guard

import (
	"cmp"
	"encoding/binary"
	"fmt"
	"log"
	"net/netip"
	"os"
	"runtime"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
	"unsafe"

	"ThroneCore/internal/winipcfg"

	"golang.org/x/sys/windows"
)

const (
	weightApp      = 15
	weightTun      = 14
	weightLoopback = 13
	weightLANDNS   = 12
	weightLAN      = 11
	weightLink     = 10
	weightAPI      = 9
	weightBlock    = 0
)

const (
	ipProtoIGMP   = 2
	ipProtoTCP    = 6
	ipProtoUDP    = 17
	ipProtoICMPv6 = 58
)

const tamperedMessage = "the kill switch firewall rules were removed (the Base Filtering Engine restarted or another program deleted them)"

const (
	errRPCServerUnavailable  = windows.Errno(1722)
	errEndpointNotRegistered = windows.Errno(1753)
)

var (
	aleLayers     = []windows.GUID{layerALEAuthConnectV4, layerALEAuthRecvAcceptV4, layerALEAuthConnectV6, layerALEAuthRecvAcceptV6}
	forwardLayers = []windows.GUID{layerIPForwardV4, layerIPForwardV6}
)

type wfpRule struct {
	name       string
	layers     []windows.GUID
	weight     uint8
	action     uint32
	conditions []fwpmFilterCondition0
}

type tunAdapter struct {
	luid  uint64
	index uint32
}

// armMode is how a session is opened and what it adds: the legacy --guard arms a dynamic session the BFE empties when the
// guard dies; the guard service's base tier is a static session with persistent filters.
type armMode struct {
	dynamic     bool
	filterFlags uint32
	// narrow limits the core's permit to the VPN servers and the DoH resolvers instead of all of its traffic.
	narrow bool
}

// wfpTarget is where installRules puts filters and how it names, flags and keys them.
type wfpTarget struct {
	// provider is nil for boot-time filters, which may only reference built-in objects.
	provider *windows.GUID
	// sublayer is zero for the default sublayer.
	sublayer    windows.GUID
	filterFlags uint32
	// keyTier, when set, gives every filter the deterministic key filterKey(keyTier, ...); otherwise the BFE picks one.
	keyTier    string
	namePrefix string
}

type installedFilter struct {
	id  uint64
	key windows.GUID
}

func filterIDs(filters []installedFilter) []uint64 {
	ids := make([]uint64, len(filters))
	for i, filter := range filters {
		ids[i] = filter.id
	}
	return ids
}

func filterKeys(filters []installedFilter) []windows.GUID {
	keys := make([]windows.GUID, len(filters))
	for i, filter := range filters {
		keys[i] = filter.key
	}
	return keys
}

type wfpBackend struct {
	tunName  string
	stop     chan struct{}
	stopOnce sync.Once
	wg       sync.WaitGroup

	// access guards engine and every field below it.
	access     sync.Mutex
	engine     uintptr
	target     wfpTarget
	provider   windows.GUID
	sublayer   windows.GUID
	blockAll   []uint64
	tuns       []tunAdapter
	tunFilters []uint64
}

// Not GetCurrentProcessToken: that pseudo-handle needs Windows 8, and on Windows 7 every query through it fails.
func tokenElevated() bool {
	var token windows.Token
	if windows.OpenProcessToken(windows.CurrentProcess(), windows.TOKEN_QUERY, &token) != nil {
		return false
	}
	defer token.Close()
	return token.IsElevated()
}

func newBackend() (backend, error) {
	if !tokenElevated() {
		return nil, newError(CodePrivilege, "the kill switch needs the core to run with administrator rights")
	}
	return &wfpBackend{stop: make(chan struct{})}, nil
}

func (b *wfpBackend) Arm(cfg *config, events chan<- Event) error {
	appIDs, skipped, err := resolveAppIDs(cfg.ExtraPaths)
	defer freeAppIDs(appIDs)
	if err != nil {
		return err
	}
	var tuns []tunAdapter
	b.tunName = cfg.TunName
	if b.tunName != "" {
		if tuns, err = findTuns(b.tunName); err != nil {
			return err
		}
	}
	if err = b.arm(cfg, tuns, appIDs, armMode{dynamic: true}); err != nil {
		return err
	}
	if len(skipped) > 0 {
		select {
		case events <- Event{Message: "the kill switch cannot exempt " + strings.Join(skipped, "; ")}:
		default:
		}
	}
	b.wg.Add(1)
	goSafe(events, func() {
		defer b.wg.Done()
		b.watchdog(events)
	})
	if b.tunName != "" {
		b.wg.Add(1)
		goSafe(events, func() {
			defer b.wg.Done()
			watchInterfaces(b.stop, 5*time.Second, b.recheck)
		})
	}
	return nil
}

// arm installs base, block-all and tun rules in one transaction. Only the legacy --guard calls it, with a dynamic mode: a
// static session here would leave filters behind that nothing tracks. The guard service builds its tiers from the same rules.
func (b *wfpBackend) arm(cfg *config, tuns []tunAdapter, appIDs []*fwpByteBlob, mode armMode) error {
	if !mode.dynamic {
		return newError(CodeInternal, "the legacy kill switch only arms dynamic sessions")
	}
	b.access.Lock()
	defer b.access.Unlock()
	engine, err := openEngine(ProductName+" kill switch", mode.dynamic)
	if err != nil {
		return err
	}
	b.engine, b.tuns = engine, tuns
	var pin runtime.Pinner
	defer pin.Unpin()
	err = wfpTransaction(b.engine, func() (err error) {
		if err = b.addSublayer(mode); err != nil {
			return err
		}
		if _, err = b.install(baseRules(cfg, appIDs, &pin, mode.narrow)); err != nil {
			return err
		}
		if b.blockAll, err = b.install(blockRules()); err != nil {
			return err
		}
		b.tunFilters, err = b.install(tunRules(tuns, &pin))
		return err
	})
	if err != nil {
		b.closeEngine()
		return fmt.Errorf("install the kill switch rules: %w", err)
	}
	if b.tunName != "" {
		b.logTun()
	}
	return nil
}

func (b *wfpBackend) Disarm() {
	b.stopOnce.Do(func() { close(b.stop) })
	b.wg.Wait()
	b.access.Lock()
	defer b.access.Unlock()
	b.closeEngine()
}

// Closing a dynamic session makes the Base Filtering Engine delete every object added through it.
func (b *wfpBackend) closeEngine() {
	if b.engine == 0 {
		return
	}
	if err := fwpmEngineClose0(b.engine); err != nil {
		log.Printf("guard: close the filtering engine: %v", err)
	}
	b.engine = 0
}

func (b *wfpBackend) addSublayer(mode armMode) error {
	var err error
	if b.provider, err = windows.GenerateGUID(); err != nil {
		return err
	}
	if b.sublayer, err = windows.GenerateGUID(); err != nil {
		return err
	}
	provider := fwpmProvider0{providerKey: b.provider, displayData: displayData(ProductName)}
	if err = fwpmProviderAdd0(b.engine, &provider); err != nil {
		return fmt.Errorf("add provider: %w", err)
	}
	sublayer := fwpmSublayer0{
		subLayerKey: b.sublayer,
		displayData: displayData(ProductName + " kill switch"),
		providerKey: &b.provider,
		weight:      0xFFFF,
	}
	if err = fwpmSubLayerAdd0(b.engine, &sublayer); err != nil {
		return fmt.Errorf("add sublayer: %w", err)
	}
	b.target = wfpTarget{provider: &b.provider, sublayer: b.sublayer, filterFlags: mode.filterFlags, namePrefix: ProductName + ": "}
	return nil
}

func (b *wfpBackend) install(rules []wfpRule) ([]uint64, error) {
	installed, err := installRules(b.engine, rules, &b.target)
	if err != nil {
		return nil, err
	}
	return filterIDs(installed), nil
}

func (b *wfpBackend) recheck() {
	tuns, err := findTuns(b.tunName)
	if err != nil {
		log.Printf("guard: %v", err)
		return
	}
	b.access.Lock()
	defer b.access.Unlock()
	if slices.Equal(tuns, b.tuns) {
		return
	}
	var pin runtime.Pinner
	defer pin.Unpin()
	var ids []uint64
	err = wfpTransaction(b.engine, func() (err error) {
		if ids, err = b.install(tunRules(tuns, &pin)); err != nil {
			return err
		}
		for _, id := range b.tunFilters {
			if err = fwpmFilterDeleteById0(b.engine, id); err != nil {
				return fmt.Errorf("delete filter %d: %w", id, err)
			}
		}
		return nil
	})
	if err != nil {
		log.Printf("guard: update the tun permits: %v", err)
		return
	}
	b.tuns, b.tunFilters = tuns, ids
	b.logTun()
}

func (b *wfpBackend) logTun() {
	logTuns(b.tunName, b.tuns)
}

func logTuns(name string, tuns []tunAdapter) {
	if len(tuns) == 0 {
		log.Printf("guard: tun %s is absent", name)
	}
	for _, tun := range tuns {
		log.Printf("guard: tun %s is LUID %#x, index %d", name, tun.luid, tun.index)
	}
}

func (b *wfpBackend) watchdog(events chan<- Event) {
	ticker := time.NewTicker(5 * time.Second)
	defer ticker.Stop()
	for {
		select {
		case <-b.stop:
			return
		case <-ticker.C:
		}
		if err := b.verify(); err != nil {
			log.Printf("guard: %v", err)
			select {
			case events <- Event{Fatal: true, Code: CodeTampered, Message: tamperedMessage}:
			case <-b.stop:
			}
			return
		}
	}
}

func (b *wfpBackend) verify() error {
	b.access.Lock()
	defer b.access.Unlock()
	for _, id := range b.blockAll {
		var filter *fwpmFilter0
		if err := fwpmFilterGetById0(b.engine, id, &filter); err != nil {
			return fmt.Errorf("look up block filter %d: %w", id, err)
		}
		fwpmFreeMemory0(unsafe.Pointer(&filter))
	}
	return nil
}

// openEngine opens a session on the Base Filtering Engine; dynamic sessions take their objects with them when closed.
func openEngine(name string, dynamic bool) (uintptr, error) {
	session := fwpmSession0{
		displayData:          displayData(name),
		txnWaitTimeoutInMSec: 10 * 1000,
	}
	if dynamic {
		session.flags = fwpmSessionFlagDynamic
	}
	var engine uintptr
	if err := fwpmEngineOpen0(&session, &engine); err != nil {
		switch err {
		case windows.ERROR_ACCESS_DENIED:
			return 0, newError(CodePrivilege, "the filtering engine refused access: %v", err)
		case errEndpointNotRegistered, errRPCServerUnavailable:
			return 0, newError(CodeUnsupported, "the Base Filtering Engine (BFE) service is not running: %v", err)
		}
		return 0, fmt.Errorf("open the filtering engine: %w", err)
	}
	return engine, nil
}

func wfpTransaction(engine uintptr, fn func() error) error {
	if err := fwpmTransactionBegin0(engine); err != nil {
		return fmt.Errorf("begin transaction: %w", err)
	}
	if err := fn(); err != nil {
		_ = fwpmTransactionAbort0(engine)
		return err
	}
	if err := fwpmTransactionCommit0(engine); err != nil {
		_ = fwpmTransactionAbort0(engine)
		return fmt.Errorf("commit transaction: %w", err)
	}
	return nil
}

// installRules adds every rule on every one of its layers; ruleKeys must stay in step with the keys it gives.
func installRules(engine uintptr, rules []wfpRule, target *wfpTarget) ([]installedFilter, error) {
	var installed []installedFilter
	ordinals := make(map[string]int)
	for _, rule := range rules {
		for _, layer := range rule.layers {
			var key windows.GUID
			if target.keyTier != "" {
				tag := rule.name + "|" + layer.String()
				key = filterKey(target.keyTier, rule.name, layer, ordinals[tag])
				ordinals[tag]++
			}
			id, err := addFilter(engine, rule, layer, target, key)
			if err != nil {
				return nil, fmt.Errorf("add filter %q: %w", rule.name, err)
			}
			installed = append(installed, installedFilter{id: id, key: key})
		}
	}
	return installed, nil
}

func addFilter(engine uintptr, rule wfpRule, layer windows.GUID, target *wfpTarget, key windows.GUID) (uint64, error) {
	filter := fwpmFilter0{
		filterKey:   key,
		displayData: displayData(target.namePrefix + rule.name),
		flags:       target.filterFlags,
		providerKey: target.provider,
		layerKey:    layer,
		subLayerKey: target.sublayer,
		weight:      fwpValue0{typ: fwpUint8, value: uintptr(rule.weight)},
		action:      fwpmAction0{typ: rule.action},
	}
	if len(rule.conditions) > 0 {
		filter.numFilterConditions = uint32(len(rule.conditions))
		filter.filterCondition = &rule.conditions[0]
	}
	var id uint64
	err := fwpmFilterAdd0(engine, &filter, &id)
	runtime.KeepAlive(rule.conditions)
	runtime.KeepAlive(target)
	return id, err
}

func resolveAppIDs(extraPaths []string) (appIDs []*fwpByteBlob, skipped []string, err error) {
	self, err := os.Executable()
	if err != nil {
		return nil, nil, fmt.Errorf("locate the core executable: %w", err)
	}
	appID, err := appIDFromFile(self)
	if err != nil {
		return nil, nil, fmt.Errorf("resolve the app ID of %s: %w", self, err)
	}
	appIDs = append(appIDs, appID)
	known := []string{self}
	for _, path := range slices.Concat(extraPaths, permittedExecutables) {
		if slices.ContainsFunc(known, func(other string) bool { return strings.EqualFold(other, path) }) {
			continue
		}
		known = append(known, path)
		if appID, err = appIDFromFile(path); err != nil {
			skipped = append(skipped, fmt.Sprintf("%s (%v)", path, err))
			continue
		}
		appIDs = append(appIDs, appID)
	}
	return appIDs, skipped, nil
}

// freeAppIDs releases the blobs FwpmGetAppIdFromFileName0 allocated.
func freeAppIDs(appIDs []*fwpByteBlob) {
	for i := range appIDs {
		if appIDs[i] != nil {
			fwpmFreeMemory0(unsafe.Pointer(&appIDs[i]))
		}
	}
}

func appIDFromFile(path string) (*fwpByteBlob, error) {
	name, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return nil, err
	}
	var appID *fwpByteBlob
	if err = fwpmGetAppIdFromFileName0(name, &appID); err != nil {
		return nil, err
	}
	return appID, nil
}

// Matched by alias only: matching the tun's address would also permit a LAN that reuses its range.
func findTuns(name string) ([]tunAdapter, error) {
	rows, err := winipcfg.GetIfTable2Ex(winipcfg.MibIfEntryNormal)
	if err != nil {
		return nil, fmt.Errorf("list network interfaces: %w", err)
	}
	var tuns []tunAdapter
	for i := range rows {
		if isTunAlias(rows[i].Alias(), name) {
			tuns = append(tuns, tunAdapter{luid: uint64(rows[i].InterfaceLUID), index: rows[i].InterfaceIndex})
		}
	}
	slices.SortFunc(tuns, func(a, b tunAdapter) int { return cmp.Compare(a.luid, b.luid) })
	return tuns, nil
}

// Windows names a new adapter "throne-tun 2" while a stale instance still holds the plain name.
func isTunAlias(alias, name string) bool {
	if len(alias) < len(name) || !strings.EqualFold(alias[:len(name)], name) {
		return false
	}
	if len(alias) == len(name) {
		return true
	}
	number, ok := strings.CutPrefix(alias[len(name):], " ")
	_, err := strconv.ParseUint(number, 10, 16)
	return ok && err == nil
}

func appConditions(appIDs []*fwpByteBlob) []fwpmFilterCondition0 {
	apps := make([]fwpmFilterCondition0, len(appIDs))
	for i, appID := range appIDs {
		apps[i] = condition(conditionALEAppID, fwpMatchEqual, fwpByteBlobType, uintptr(unsafe.Pointer(appID)))
	}
	return apps
}

// baseRules are the permits beneath the block-all: the core's own traffic, loopback, the API, LAN and link protocols. The
// guard service's base tier (narrow) leaves the API out: a persistent inbound permit would outlive the service, so the
// service keeps it in its runtime tier instead (apiRules).
func baseRules(cfg *config, appIDs []*fwpByteBlob, pin *runtime.Pinner, narrow bool) []wfpRule {
	rules := append(appRules(cfg, appIDs, pin, narrow), loopbackRule())
	if !narrow {
		rules = append(rules, apiRules(cfg)...)
	}
	if cfg.AllowLAN {
		rules = append(rules, lanRules(pin)...)
	}
	return append(rules, linkRules(pin)...)
}

// apiRules let peers open connections to the API's TCP port; none when the API does not listen.
func apiRules(cfg *config) []wfpRule {
	if cfg.APIPort == 0 {
		return nil
	}
	// ALE authorizes the whole flow: an accepted connection's replies never reach the connect layer's block.
	return []wfpRule{{"permit the " + ProductName + " API", []windows.GUID{layerALEAuthRecvAcceptV4, layerALEAuthRecvAcceptV6}, weightAPI, fwpActionPermit, []fwpmFilterCondition0{
		equal8(conditionIPProtocol, ipProtoTCP), equal16(conditionIPLocalPort, cfg.APIPort),
	}}}
}

// appRules permit the core's traffic: all of it (legacy --guard), or narrowed to the DoH resolvers on TCP/443 and the VPN servers.
func appRules(cfg *config, appIDs []*fwpByteBlob, pin *runtime.Pinner, narrow bool) []wfpRule {
	apps := appConditions(appIDs)
	if len(apps) == 0 {
		return nil
	}
	if !narrow {
		return []wfpRule{{"permit " + ProductName, aleLayers, weightApp, fwpActionPermit, apps}}
	}
	https := []fwpmFilterCondition0{equal8(conditionIPProtocol, ipProtoTCP), equal16(conditionIPRemotePort, 443)}
	var doh4, doh6 []fwpmFilterCondition0
	for _, addr := range cfg.DoHIPs {
		if addr.Is4() {
			doh4 = append(doh4, equalAddr(pin, conditionIPRemoteAddress, addr))
		} else {
			doh6 = append(doh6, equalAddr(pin, conditionIPRemoteAddress, addr))
		}
	}
	var rules []wfpRule
	if len(doh4) > 0 {
		rules = append(rules, wfpRule{"permit the core to the DoH resolvers", []windows.GUID{layerALEAuthConnectV4}, weightApp, fwpActionPermit,
			slices.Concat(apps, https, doh4)})
	}
	if len(doh6) > 0 {
		rules = append(rules, wfpRule{"permit the core to the DoH resolvers", []windows.GUID{layerALEAuthConnectV6}, weightApp, fwpActionPermit,
			slices.Concat(apps, https, doh6)})
	}
	var v4, v6 []fwpmFilterCondition0
	for _, addr := range cfg.VPNIPs {
		if addr.Is4() {
			v4 = append(v4, equalAddr(pin, conditionIPRemoteAddress, addr))
		} else {
			v6 = append(v6, equalAddr(pin, conditionIPRemoteAddress, addr))
		}
	}
	if len(v4) > 0 {
		rules = append(rules, wfpRule{"permit the core to the VPN servers", []windows.GUID{layerALEAuthConnectV4, layerALEAuthRecvAcceptV4},
			weightApp, fwpActionPermit, slices.Concat(apps, v4)})
	}
	if len(v6) > 0 {
		rules = append(rules, wfpRule{"permit the core to the VPN servers", []windows.GUID{layerALEAuthConnectV6, layerALEAuthRecvAcceptV6},
			weightApp, fwpActionPermit, slices.Concat(apps, v6)})
	}
	return rules
}

func lanRules(pin *runtime.Pinner) []wfpRule {
	dns := []fwpmFilterCondition0{equal8(conditionIPProtocol, ipProtoTCP), equal8(conditionIPProtocol, ipProtoUDP)}
	for _, port := range lanDNSPorts {
		dns = append(dns, equal16(conditionIPRemotePort, port))
	}
	var rules []wfpRule
	for _, family := range []struct {
		prefixes                 []netip.Prefix
		connect, accept, forward windows.GUID
	}{
		{lanPrefixes4, layerALEAuthConnectV4, layerALEAuthRecvAcceptV4, layerIPForwardV4},
		{lanPrefixes6, layerALEAuthConnectV6, layerALEAuthRecvAcceptV6, layerIPForwardV6},
	} {
		remote := inPrefixes(pin, conditionIPRemoteAddress, family.prefixes)
		rules = append(rules,
			wfpRule{"block DNS to the LAN", []windows.GUID{family.connect}, weightLANDNS, fwpActionBlock, slices.Concat(remote, dns)},
			wfpRule{"permit LAN", []windows.GUID{family.connect, family.accept}, weightLAN, fwpActionPermit, remote},
			wfpRule{"permit forwarding within the LAN", []windows.GUID{family.forward}, weightLAN, fwpActionPermit, slices.Concat(
				inPrefixes(pin, conditionIPSourceAddress, family.prefixes),
				inPrefixes(pin, conditionIPDestinationAddress, family.prefixes),
			)},
		)
	}
	return rules
}

func linkRules(pin *runtime.Pinner) []wfpRule {
	udp := equal8(conditionIPProtocol, ipProtoUDP)
	icmp6 := equal8(conditionIPProtocol, ipProtoICMPv6)
	linkLocal := netip.MustParsePrefix("fe80::/10")
	remoteLinkLocal := inPrefix(pin, conditionIPRemoteAddress, linkLocal)
	localLinkLocal := inPrefix(pin, conditionIPLocalAddress, linkLocal)
	ndp := func(icmpType uint16, extra ...fwpmFilterCondition0) []fwpmFilterCondition0 {
		return append([]fwpmFilterCondition0{icmp6, equal16(conditionICMPType, icmpType), equal16(conditionICMPCode, 0)}, extra...)
	}
	connect4 := []windows.GUID{layerALEAuthConnectV4}
	accept4 := []windows.GUID{layerALEAuthRecvAcceptV4}
	connect6 := []windows.GUID{layerALEAuthConnectV6}
	accept6 := []windows.GUID{layerALEAuthRecvAcceptV6}
	both6 := []windows.GUID{layerALEAuthConnectV6, layerALEAuthRecvAcceptV6}
	rules := dhcpRules()
	return append(rules,
		// Mobile Hotspot's DHCP server; without the LAN address match anything bound to port 67 could reach the internet.
		wfpRule{"permit DHCP server", connect4, weightLink, fwpActionPermit, slices.Concat(
			[]fwpmFilterCondition0{udp, equal16(conditionIPLocalPort, 67), equal16(conditionIPRemotePort, 68)},
			inPrefixes(pin, conditionIPRemoteAddress, lanPrefixes4),
		)},
		wfpRule{"permit DHCP server", accept4, weightLink, fwpActionPermit, []fwpmFilterCondition0{
			udp, equal16(conditionIPLocalPort, 67), equal16(conditionIPRemotePort, 68),
		}},
		wfpRule{"permit DHCPv6", connect6, weightLink, fwpActionPermit, []fwpmFilterCondition0{
			udp,
			equalAddr6(pin, conditionIPRemoteAddress, netip.MustParseAddr("ff02::1:2")),
			equalAddr6(pin, conditionIPRemoteAddress, netip.MustParseAddr("ff05::1:3")),
			equal16(conditionIPRemotePort, 547), localLinkLocal, equal16(conditionIPLocalPort, 546),
		}},
		wfpRule{"permit DHCPv6", accept6, weightLink, fwpActionPermit, []fwpmFilterCondition0{
			udp, remoteLinkLocal, equal16(conditionIPRemotePort, 547), localLinkLocal, equal16(conditionIPLocalPort, 546),
		}},
		wfpRule{"permit NDP", connect6, weightLink, fwpActionPermit, ndp(133, equalAddr6(pin, conditionIPRemoteAddress, netip.MustParseAddr("ff02::2")))},
		wfpRule{"permit NDP", accept6, weightLink, fwpActionPermit, ndp(134, remoteLinkLocal)},
		wfpRule{"permit NDP", both6, weightLink, fwpActionPermit, ndp(135)},
		wfpRule{"permit NDP", both6, weightLink, fwpActionPermit, ndp(136)},
		wfpRule{"permit NDP", accept6, weightLink, fwpActionPermit, ndp(137, remoteLinkLocal)},
		wfpRule{"permit MLD", connect6, weightLink, fwpActionPermit, []fwpmFilterCondition0{
			icmp6, equal16(conditionICMPType, 130), equal16(conditionICMPType, 131), equal16(conditionICMPType, 132), equal16(conditionICMPType, 143),
		}},
		wfpRule{"permit IGMP", connect4, weightLink, fwpActionPermit, []fwpmFilterCondition0{equal8(conditionIPProtocol, ipProtoIGMP)}},
	)
}

// dhcpRules need no pinned values, so the boot-time tier can build them without a pinner.
func dhcpRules() []wfpRule {
	udp := equal8(conditionIPProtocol, ipProtoUDP)
	connect4 := []windows.GUID{layerALEAuthConnectV4}
	accept4 := []windows.GUID{layerALEAuthRecvAcceptV4}
	return []wfpRule{
		{"permit DHCP", connect4, weightLink, fwpActionPermit, []fwpmFilterCondition0{
			udp, equal16(conditionIPLocalPort, 68), equal16(conditionIPRemotePort, 67), equal32(conditionIPRemoteAddress, 0xffffffff),
		}},
		{"permit DHCP", accept4, weightLink, fwpActionPermit, []fwpmFilterCondition0{
			udp, equal16(conditionIPLocalPort, 68), equal16(conditionIPRemotePort, 67),
		}},
	}
}

func loopbackRule() wfpRule {
	return wfpRule{"permit loopback", aleLayers, weightLoopback, fwpActionPermit, []fwpmFilterCondition0{
		condition(conditionFlags, fwpMatchFlagsAllSet, fwpUint32, fwpConditionFlagIsLoopback),
	}}
}

func blockRules() []wfpRule {
	return []wfpRule{{"block everything else", slices.Concat(aleLayers, forwardLayers), weightBlock, fwpActionBlock, nil}}
}

// bootTimeRules hold from the TCP/IP driver's start until the BFE loads the persistent base tier: block-all, loopback, DHCP.
// Never change their names or order without keeping the old keys in bootTimeKeys: --unblock deletes them by key.
func bootTimeRules() []wfpRule {
	rules := []wfpRule{loopbackRule()}
	rules = append(rules, dhcpRules()...)
	return append(rules, blockRules()...)
}

func tunRules(tuns []tunAdapter, pin *runtime.Pinner) []wfpRule {
	if len(tuns) == 0 {
		return nil
	}
	var local, from, to []fwpmFilterCondition0
	for _, tun := range tuns {
		local = append(local, condition(conditionIPLocalInterface, fwpMatchEqual, fwpUint64, pinned(pin, tun.luid)))
		from = append(from, equal32(conditionSourceInterfaceIndex, tun.index))
		to = append(to, equal32(conditionDestinationInterfaceIndex, tun.index))
	}
	return []wfpRule{
		{"permit tun", aleLayers, weightTun, fwpActionPermit, local},
		{"permit forwarding from tun", forwardLayers, weightTun, fwpActionPermit, from},
		{"permit forwarding to tun", forwardLayers, weightTun, fwpActionPermit, to},
	}
}

func condition(field windows.GUID, match, typ uint32, value uintptr) fwpmFilterCondition0 {
	return fwpmFilterCondition0{fieldKey: field, matchType: match, conditionValue: fwpValue0{typ: typ, value: value}}
}

func equal8(field windows.GUID, v uint8) fwpmFilterCondition0 {
	return condition(field, fwpMatchEqual, fwpUint8, uintptr(v))
}

func equal16(field windows.GUID, v uint16) fwpmFilterCondition0 {
	return condition(field, fwpMatchEqual, fwpUint16, uintptr(v))
}

func equal32(field windows.GUID, v uint32) fwpmFilterCondition0 {
	return condition(field, fwpMatchEqual, fwpUint32, uintptr(v))
}

func equalAddr6(pin *runtime.Pinner, field windows.GUID, addr netip.Addr) fwpmFilterCondition0 {
	return condition(field, fwpMatchEqual, fwpByteArray16Type, pinned(pin, addr.As16()))
}

// equalAddr matches one address: an IPv4 one as a host-order FWP_UINT32, an IPv6 one as FWP_BYTE_ARRAY16_TYPE.
func equalAddr(pin *runtime.Pinner, field windows.GUID, addr netip.Addr) fwpmFilterCondition0 {
	addr = addr.Unmap()
	if addr.Is4() {
		v4 := addr.As4()
		return equal32(field, binary.BigEndian.Uint32(v4[:]))
	}
	return equalAddr6(pin, field, addr)
}

func inPrefixes(pin *runtime.Pinner, field windows.GUID, prefixes []netip.Prefix) []fwpmFilterCondition0 {
	conditions := make([]fwpmFilterCondition0, len(prefixes))
	for i, prefix := range prefixes {
		conditions[i] = inPrefix(pin, field, prefix)
	}
	return conditions
}

func inPrefix(pin *runtime.Pinner, field windows.GUID, prefix netip.Prefix) fwpmFilterCondition0 {
	prefix = prefix.Masked()
	if prefix.Addr().Is4() {
		addr := prefix.Addr().As4()
		mask := fwpV4AddrAndMask{addr: binary.BigEndian.Uint32(addr[:]), mask: ^uint32(0) << (32 - prefix.Bits())}
		return condition(field, fwpMatchEqual, fwpV4AddrMask, pinned(pin, mask))
	}
	mask := fwpV6AddrAndMask{addr: prefix.Addr().As16(), prefixLength: uint8(prefix.Bits())}
	return condition(field, fwpMatchEqual, fwpV6AddrMask, pinned(pin, mask))
}

// A condition value reaches WFP as a bare uintptr, which neither keeps its target alive nor follows a stack move.
func pinned[T any](pin *runtime.Pinner, v T) uintptr {
	p := &v
	pin.Pin(p)
	return uintptr(unsafe.Pointer(p))
}

func displayData(name string) fwpmDisplayData0 {
	p, _ := windows.UTF16PtrFromString(name)
	return fwpmDisplayData0{name: p}
}
