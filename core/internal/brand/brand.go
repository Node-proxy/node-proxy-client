// Package brand holds the product identity the core needs at runtime.
// script/build_go.sh overrides these with -ldflags -X from cmake/Brand.cmake values, so GUI and core always match.
package brand

var (
	// GUIExe is the GUI executable name without extension; the parent check requires it.
	GUIExe = "NodeProxyClient"
	// CoreExe is this binary's name without extension.
	CoreExe = "NodeProxyCore"
	// Name is the user-visible product name.
	Name = "Node Proxy Client"
	// ID is the lower-case machine id used for firewall objects, pipes and interface names.
	ID = "nodeproxy"
)
