package rpc

import (
	"context"
	"time"

	"ThroneCore/gen"
	"ThroneCore/internal/probe"
)

// UdpTest checks UDP through one outbound of the running instance, dialed directly, so the route rules (which may
// reject UDP) do not apply. Never builds a box of its own: only the running chain is allowed past the kill switch.
func (s *server) UdpTest(ctx context.Context, in *gen.UdpTestRequest) (*gen.UdpTestResponse, error) {
	box := currentBox()
	if box == nil {
		return &gen.UdpTestResponse{
			Ok:           To(false),
			Error:        To(errInstanceNotRunning.Error()),
			Inconclusive: To(true),
		}, nil
	}
	tag := in.GetOutboundTag()
	if tag == "" {
		tag = "proxy"
	}
	timeout := time.Duration(in.GetTimeoutMs()) * time.Millisecond
	result := probe.UDPTest(probe.TestContext(), box, tag, in.GetTargets(), timeout)
	response := &gen.UdpTestResponse{
		Ok:           To(result.OK),
		Inconclusive: To(result.Inconclusive),
	}
	if result.OK {
		latency := int32(result.Latency.Milliseconds())
		if latency < 1 {
			latency = 1
		}
		response.LatencyMs = To(latency)
	}
	if result.Error != nil {
		response.Error = To(result.Error.Error())
	}
	return response, nil
}
