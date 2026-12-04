package probe

import (
	"context"
	"errors"
	"fmt"
	"math/rand"
	"net"
	"time"

	mDNS "github.com/miekg/dns"
	E "github.com/sagernet/sing/common/exceptions"
	M "github.com/sagernet/sing/common/metadata"
	N "github.com/sagernet/sing/common/network"
)

// The UDP check's default targets: OpenDNS, which secure chain mode already reaches over DoH, so the kill switch and the
// proxy's own allow lists see nothing new. Plain DNS over UDP, port 53.
var DefaultUDPTestTargets = []string{"208.67.222.2:53", "208.67.220.2:53"}

const DefaultUDPTestTimeout = 5 * time.Second

// The TCP control dial that tells "no UDP" from "nothing works".
const udpTestControlTimeout = 5 * time.Second

// UDPTestResult: OK with Latency (the DNS round trip, the UDP ASSOCIATE excluded), or Error. Inconclusive when the
// outbound could not carry TCP either, so the failure says nothing about UDP.
type UDPTestResult struct {
	OK           bool
	Latency      time.Duration
	Error        error
	Inconclusive bool
}

// UDPTest sends a DNS query (A example.com) over UDP to each target in turn straight through the outbound tagged tag,
// past the route rules, until one answers with the query's ID. Each target gets an equal share of timeout.
func UDPTest(ctx context.Context, i Box, tag string, targets []string, timeout time.Duration) UDPTestResult {
	if timeout <= 0 {
		timeout = DefaultUDPTestTimeout
	}
	if len(targets) == 0 {
		targets = DefaultUDPTestTargets
	}
	outbound, found := i.Outbound().Outbound(tag)
	if !found {
		return UDPTestResult{Error: fmt.Errorf("no outbound with tag %s found", tag), Inconclusive: true}
	}
	if err := awaitTunnels(ctx, i, tag); err != nil {
		return UDPTestResult{Error: err, Inconclusive: true}
	}
	supportsUDP := false
	for _, network := range outbound.Network() {
		if network == N.NetworkUDP {
			supportsUDP = true
			break
		}
	}
	if !supportsUDP {
		return UDPTestResult{Error: fmt.Errorf("outbound %s (%s) cannot carry UDP", tag, outbound.Type())}
	}

	deadline := time.Now().Add(timeout)
	share := timeout / time.Duration(len(targets))
	var lastErr error
	for idx, target := range targets {
		remaining := time.Until(deadline)
		if remaining <= 0 || ctx.Err() != nil {
			break
		}
		attempt := share
		// The last target takes whatever the earlier ones left.
		if idx == len(targets)-1 || attempt > remaining {
			attempt = remaining
		}
		latency, err := udpDNSExchange(ctx, outbound, M.ParseSocksaddr(target), attempt)
		if err == nil {
			return UDPTestResult{OK: true, Latency: latency}
		}
		lastErr = E.Cause(err, target)
	}
	if lastErr == nil {
		lastErr = ctx.Err()
	}
	if lastErr == nil {
		lastErr = errors.New("no UDP target was tried")
	}
	if ctx.Err() != nil {
		return UDPTestResult{Error: lastErr, Inconclusive: true}
	}

	// UDP failed; when TCP through the same outbound fails too, the connection itself is down, not the proxy's UDP.
	control := M.ParseSocksaddr(targets[0])
	control.Port = 443
	controlCtx, cancel := context.WithTimeout(ctx, udpTestControlTimeout)
	defer cancel()
	conn, err := outbound.DialContext(controlCtx, N.NetworkTCP, control)
	if err != nil {
		return UDPTestResult{Error: E.Cause(err, "the connection does not work over TCP either"), Inconclusive: true}
	}
	go func() { _ = conn.Close() }()
	return UDPTestResult{Error: lastErr}
}

type udpPacketDialer interface {
	DialContext(ctx context.Context, network string, destination M.Socksaddr) (net.Conn, error)
}

func udpDNSExchange(parent context.Context, dialer udpPacketDialer, target M.Socksaddr, timeout time.Duration) (time.Duration, error) {
	ctx, cancel := context.WithTimeout(parent, timeout)
	defer cancel()

	query := new(mDNS.Msg)
	query.SetQuestion("example.com.", mDNS.TypeA)
	query.Id = uint16(rand.Intn(0x10000))
	query.RecursionDesired = true
	packed, err := query.Pack()
	if err != nil {
		return 0, err
	}

	conn, err := dialer.DialContext(ctx, N.NetworkUDP, target)
	if err != nil {
		return 0, E.Cause(err, "open UDP")
	}
	// A proxied packet conn may ignore deadlines; closing it unblocks the read either way.
	done := make(chan struct{})
	defer close(done)
	go func() {
		select {
		case <-ctx.Done():
		case <-done:
		}
		_ = conn.Close()
	}()
	if deadline, ok := ctx.Deadline(); ok {
		_ = conn.SetDeadline(deadline)
	}

	started := time.Now()
	if _, err := conn.Write(packed); err != nil {
		return 0, E.Cause(err, "send UDP")
	}
	buffer := make([]byte, 4096)
	for {
		n, err := conn.Read(buffer)
		if err != nil {
			if ctx.Err() != nil {
				return 0, errors.New("no UDP answer within the timeout")
			}
			return 0, E.Cause(err, "read UDP")
		}
		var answer mDNS.Msg
		if answer.Unpack(buffer[:n]) != nil || !answer.Response || answer.Id != query.Id {
			// Not ours: keep waiting for the real answer until the deadline.
			continue
		}
		return time.Since(started), nil
	}
}
