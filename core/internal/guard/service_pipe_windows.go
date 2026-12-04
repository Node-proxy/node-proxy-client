package guard

// The guard service's pipe protocol: one command per line, one JSON reply line per command.
//   ARM <Config JSON>          arm (or re-arm with) this configuration; saved, survives reboots. Its extra_paths are ignored.
//   SET_VPN_IPS <JSON array>   replace the VPN server addresses the core may reach (at most maxVPNIPs)
//   STATUS                     report only
//   RELEASE                    remove every rule and save the state disarmed (the user's "Disconnect"); the caller is logged
//   REARM                      arm again with the saved configuration
// Every interactive user may send every command (the pipe's DACL), so none of them may widen the core's permits beyond the
// VPN servers and DoH resolvers it is given.

import (
	"bufio"
	"encoding/json"
	"fmt"
	"log"
	"net"
	"runtime/debug"
	"strings"
	"time"
	"unsafe"

	"github.com/tailscale/go-winio"
	"golang.org/x/sys/windows"
)

const (
	maxCommandBytes = 1 << 20
	// Interactive users get FILE_READ_DATA|FILE_WRITE_DATA|FILE_READ_EA|FILE_READ_ATTRIBUTES|FILE_WRITE_ATTRIBUTES|READ_CONTROL|
	// SYNCHRONIZE (0x0012018B) and never FILE_CREATE_PIPE_INSTANCE (part of GENERIC_WRITE), so no user can serve a rogue
	// instance of the pipe. Clients open it with GENERIC_READ | FILE_WRITE_DATA.
	pipeSDDL = "D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x0012018B;;;IU)"
)

var (
	modkernel32                     = windows.NewLazySystemDLL("kernel32.dll")
	procGetNamedPipeClientProcessId = modkernel32.NewProc("GetNamedPipeClientProcessId")
)

// pipeReply is the single JSON line the service answers every command with.
type pipeReply struct {
	OK    bool   `json:"ok"`
	Code  string `json:"code,omitempty"`
	Error string `json:"error,omitempty"`
	// Armed: the saved state says the block is on. Enforced: the base tier is installed for it (no re-arm pending).
	Armed      bool     `json:"armed"`
	Enforced   bool     `json:"enforced"`
	AllowLAN   bool     `json:"allow_lan"`
	VPNIPs     []string `json:"vpn_ips,omitempty"`
	TunPresent bool     `json:"tun_present"`
	Warnings   []string `json:"warnings,omitempty"`
}

func (s *guardService) serve() error {
	listener, err := winio.ListenPipe(GuardPipeName, &winio.PipeConfig{
		SecurityDescriptor: pipeSDDL,
		InputBufferSize:    64 << 10,
		OutputBufferSize:   64 << 10,
	})
	if err != nil {
		return err
	}
	s.listener = listener
	s.wg.Add(1)
	go func() {
		defer s.wg.Done()
		for {
			conn, err := listener.Accept()
			if err != nil {
				select {
				case <-s.stop:
					return
				default:
				}
				log.Printf("guard service: accept: %v", err)
				time.Sleep(100 * time.Millisecond)
				continue
			}
			go safely("pipe client", func() { s.handleConn(conn) })
		}
	}()
	return nil
}

// handleConn answers each command line until the client hangs up or idles for two minutes.
func (s *guardService) handleConn(conn net.Conn) {
	defer conn.Close()
	scanner := bufio.NewScanner(conn)
	scanner.Buffer(make([]byte, 0, 64<<10), maxCommandBytes)
	for {
		_ = conn.SetReadDeadline(time.Now().Add(2 * time.Minute))
		if !scanner.Scan() {
			return
		}
		reply := s.dispatch(strings.TrimSpace(scanner.Text()), conn)
		data, err := json.Marshal(reply)
		if err != nil {
			data = []byte(`{"ok":false,"code":"internal","error":"cannot encode the reply"}`)
		}
		_ = conn.SetWriteDeadline(time.Now().Add(10 * time.Second))
		if _, err = conn.Write(append(data, '\n')); err != nil {
			return
		}
	}
}

func (s *guardService) dispatch(line string, conn net.Conn) (reply pipeReply) {
	verb, arg, _ := strings.Cut(line, " ")
	verb = strings.ToUpper(strings.TrimSpace(verb))
	arg = strings.TrimSpace(arg)
	s.mu.Lock()
	defer s.mu.Unlock()
	defer func() {
		if r := recover(); r != nil {
			log.Printf("guard service: panic in %s: %v\n%s", verb, r, debug.Stack())
			reply = s.replyLocked(newError(CodeInternal, "internal error: %v", r))
		}
	}()
	if verb != "STATUS" {
		log.Printf("guard service: command %s", verb)
	}
	switch verb {
	case "ARM":
		return s.replyLocked(s.commandArmLocked(arg))
	case "REARM":
		s.state.Armed = true
		s.saveLocked()
		if err := s.armLocked(s.state.Config); err != nil {
			s.armErr = err
			return s.replyLocked(err)
		}
		return s.replyLocked(nil)
	case "RELEASE":
		// Any interactive user may lift the block (the user's Disconnect), so who did is kept in the log.
		log.Printf("guard service: RELEASE requested by %s", pipeClient(conn))
		return s.replyLocked(s.releaseLocked())
	case "SET_VPN_IPS":
		return s.replyLocked(s.commandSetVPNIPsLocked(arg))
	case "STATUS":
		return s.replyLocked(nil)
	}
	return s.replyLocked(newError(CodeConfig, "unknown command %q", verb))
}

func (s *guardService) commandArmLocked(arg string) error {
	var raw Config
	if err := json.Unmarshal([]byte(arg), &raw); err != nil {
		return newError(CodeConfig, "invalid configuration: %v", err)
	}
	// Never taken from the pipe: the service permits only the core images it finds itself (serviceCoreImages).
	raw.ExtraPaths = nil
	if _, err := normalizeConfig(raw); err != nil {
		return err
	}
	raw.KeepStates = false
	// An ARM without addresses keeps the saved ones, so the next boot still reaches the last VPN server; one with addresses
	// replaces them.
	if vpnIPs := cleanVPNIPs(raw.VPNIPs); len(vpnIPs) > 0 {
		raw.VPNIPs = vpnIPs
	} else {
		raw.VPNIPs = cleanVPNIPs(s.state.Config.VPNIPs)
	}
	// Saved before arming: a failed arm stays armed and the watchdog retries it, rather than leaving the machine open.
	s.state = serviceState{Version: stateVersion, Armed: true, Config: raw}
	s.saveLocked()
	if err := s.armLocked(raw); err != nil {
		s.armErr = err
		return err
	}
	return nil
}

func (s *guardService) commandSetVPNIPsLocked(arg string) error {
	var values []string
	if err := json.Unmarshal([]byte(arg), &values); err != nil {
		return newError(CodeConfig, "SET_VPN_IPS takes a JSON array of addresses: %v", err)
	}
	if len(values) > maxVPNIPs {
		return newError(CodeConfig, "SET_VPN_IPS takes at most %d addresses", maxVPNIPs)
	}
	if _, err := parseVPNIPs(values); err != nil {
		return err
	}
	// Replaces the list: addresses of servers no longer dialed stop being permitted.
	s.state.Config.VPNIPs = cleanVPNIPs(values)
	s.saveLocked()
	if !s.state.Armed {
		return nil
	}
	if err := s.armLocked(s.state.Config); err != nil {
		s.armErr = err
		return err
	}
	return nil
}

func (s *guardService) replyLocked(err error) pipeReply {
	reply := pipeReply{
		OK:         err == nil,
		Armed:      s.state.Armed,
		Enforced:   s.state.Armed && s.cfg != nil && s.armErr == nil,
		AllowLAN:   s.state.Config.AllowLAN,
		VPNIPs:     s.state.Config.VPNIPs,
		TunPresent: len(s.rt.tuns) > 0,
	}
	if len(s.skipped) > 0 {
		reply.Warnings = append(reply.Warnings, "the kill switch cannot exempt "+strings.Join(s.skipped, "; "))
	}
	if err != nil {
		reply.Code = errorCode(err)
		reply.Error = err.Error()
	}
	return reply
}

// pipeClient names the process at the other end of conn for the log: its PID and image path, as far as they can be read.
func pipeClient(conn net.Conn) string {
	handle, ok := conn.(interface{ Fd() uintptr })
	if !ok {
		return "an unknown process"
	}
	var pid uint32
	if r1, _, err := procGetNamedPipeClientProcessId.Call(handle.Fd(), uintptr(unsafe.Pointer(&pid))); r1 == 0 {
		return fmt.Sprintf("an unknown process (%v)", err)
	}
	process, err := windows.OpenProcess(windows.PROCESS_QUERY_LIMITED_INFORMATION, false, pid)
	if err != nil {
		return fmt.Sprintf("process %d (image unknown: %v)", pid, err)
	}
	defer windows.CloseHandle(process)
	buffer := make([]uint16, 32768)
	size := uint32(len(buffer))
	if err = windows.QueryFullProcessImageName(process, 0, &buffer[0], &size); err != nil {
		return fmt.Sprintf("process %d (image unknown: %v)", pid, err)
	}
	return fmt.Sprintf("process %d (%s)", pid, windows.UTF16ToString(buffer[:size]))
}
