package main

import (
	"flag"
	"fmt"
	"net"
	"os"
	"os/signal"
	"strings"
	"syscall"
)

type stunRole string

const (
	stunRoleStandalone stunRole = "standalone"
	stunRolePrimary    stunRole = "primary"
	stunRoleSecondary  stunRole = "secondary"
)

type options struct {
	bindHost           string
	tcpPort            int
	stunPort           int
	stunPublicIP       string
	stunSecondaryIP    string
	stunSecondaryPort  int
	stunRole           string
	stunPeerIP         string
	stunControlAddress string
	fixtureClones      int
	fixturePeerPort    int
	fixturePeerHost    string
	statusFile         string
	verbose            bool
	extraArgs          []string
}

type servicePlan struct {
	authLobby bool
}

func planServices(role stunRole) servicePlan {
	return servicePlan{authLobby: role != stunRoleSecondary}
}

func parseOptions() options {
	var value options
	flag.StringVar(&value.bindHost, "bind", "127.0.0.1", "bind IPv4 address")
	flag.IntVar(&value.tcpPort, "tcp-port", 3074, "auth/lobby TCP port")
	flag.IntVar(&value.stunPort, "stun-port", 3478, "STUN UDP port")
	flag.StringVar(&value.stunPublicIP, "stun-public-ip", os.Getenv("BOZ_STUN_PUBLIC_IP"), "public IPv4 advertised by a distributed STUN server")
	flag.StringVar(&value.stunSecondaryIP, "stun-secondary-ip", os.Getenv("BOZ_STUN_SECONDARY_IP"), "secondary public IPv4 for RFC3489 STUN")
	flag.IntVar(&value.stunSecondaryPort, "stun-secondary-port", 3479, "secondary STUN UDP port for RFC3489 STUN")
	flag.StringVar(&value.stunRole, "stun-role", string(stunRoleStandalone), "STUN role: standalone, primary, or secondary")
	flag.StringVar(&value.stunPeerIP, "stun-peer-ip", os.Getenv("BOZ_STUN_PEER_IP"), "other VPS public IPv4 for distributed RFC3489 STUN")
	flag.StringVar(&value.stunControlAddress, "stun-control-address", "127.0.0.1:3490", "localhost FRP-forwarded STUN control TCP address")
	flag.IntVar(&value.fixtureClones, "fixture-clones", 0, "duplicate the first matchmaking descriptor")
	flag.IntVar(&value.fixturePeerPort, "fixture-peer-port", 0, "enable a fixture UDP peer")
	flag.StringVar(&value.fixturePeerHost, "fixture-peer-host", "", "fixture peer advertised IPv4 address")
	flag.StringVar(&value.statusFile, "status-file", "", "write the public status for the web dashboard to this JSON file")
	flag.BoolVar(&value.verbose, "verbose", false, "enable debug logging")
	flag.Parse()
	value.extraArgs = flag.Args()
	return value
}

func validateOptions(value options) error {
	if len(value.extraArgs) != 0 {
		return fmt.Errorf("unexpected positional arguments: %s", strings.Join(value.extraArgs, " "))
	}
	if net.ParseIP(value.bindHost).To4() == nil {
		return fmt.Errorf("--bind must be an IPv4 address")
	}
	if value.tcpPort < 0 || value.tcpPort > 65535 || value.stunPort < 0 || value.stunPort > 65535 ||
		value.stunSecondaryPort < 0 || value.stunSecondaryPort > 65535 {
		return fmt.Errorf("service ports must be between 0 and 65535")
	}
	if value.fixtureClones < 0 {
		value.fixtureClones = 0
	}
	return nil
}

func validateSTUNTopology(value options) (net.IP, error) {
	if value.stunSecondaryIP == "" {
		return nil, nil
	}
	primaryIP := net.ParseIP(value.bindHost).To4()
	secondaryIP := net.ParseIP(value.stunSecondaryIP).To4()
	if secondaryIP == nil {
		return nil, fmt.Errorf("--stun-secondary-ip must be an IPv4 address")
	}
	if primaryIP.IsUnspecified() {
		return nil, fmt.Errorf("--stun-secondary-ip requires --bind to be the primary public IPv4, not 0.0.0.0")
	}
	if primaryIP.Equal(secondaryIP) {
		return nil, fmt.Errorf("--stun-secondary-ip must differ from --bind")
	}
	if value.stunPort != 0 && value.stunPort == value.stunSecondaryPort {
		return nil, fmt.Errorf("--stun-secondary-port must differ from --stun-port")
	}
	return secondaryIP, nil
}

func validateDistributedSTUNTopology(value options) (stunRole, net.IP, net.IP, error) {
	role := stunRole(value.stunRole)
	switch role {
	case stunRoleStandalone:
		if value.stunPeerIP != "" {
			return "", nil, nil, fmt.Errorf("--stun-peer-ip requires --stun-role primary or secondary")
		}
		if value.stunPublicIP != "" {
			return "", nil, nil, fmt.Errorf("--stun-public-ip requires --stun-role primary or secondary")
		}
		return role, nil, nil, nil
	case stunRolePrimary, stunRoleSecondary:
	default:
		return "", nil, nil, fmt.Errorf("invalid --stun-role %q", value.stunRole)
	}
	if value.stunSecondaryIP != "" {
		return "", nil, nil, fmt.Errorf("--stun-secondary-ip cannot be used with distributed STUN roles")
	}
	bindIP := net.ParseIP(value.bindHost).To4()
	if bindIP == nil {
		return "", nil, nil, fmt.Errorf("--bind must be an IPv4 address")
	}
	localPublicIP := bindIP
	if value.stunPublicIP != "" {
		localPublicIP = net.ParseIP(value.stunPublicIP).To4()
		if localPublicIP == nil || localPublicIP.IsUnspecified() {
			return "", nil, nil, fmt.Errorf("--stun-public-ip must be a concrete IPv4 address")
		}
	} else if bindIP.IsUnspecified() {
		return "", nil, nil, fmt.Errorf("distributed STUN with a wildcard --bind requires --stun-public-ip")
	}
	peerIP := net.ParseIP(value.stunPeerIP).To4()
	if peerIP == nil || peerIP.IsUnspecified() || peerIP.Equal(localPublicIP) {
		return "", nil, nil, fmt.Errorf("--stun-peer-ip must be the other VPS's distinct public IPv4")
	}
	if value.stunPort == 0 || value.stunSecondaryPort == 0 || value.stunPort == value.stunSecondaryPort {
		return "", nil, nil, fmt.Errorf("distributed STUN requires distinct non-zero --stun-port and --stun-secondary-port values")
	}
	if err := validateSTUNControlAddress(value.stunControlAddress); err != nil {
		return "", nil, nil, err
	}
	if role == stunRoleSecondary && value.statusFile != "" {
		return "", nil, nil, fmt.Errorf("the secondary STUN server has no status file")
	}
	if role == stunRoleSecondary && (value.fixtureClones != 0 || value.fixturePeerPort != 0) {
		return "", nil, nil, fmt.Errorf("the secondary STUN server cannot run fixtures")
	}
	return role, localPublicIP, peerIP, nil
}

func run(value options) error {
	if err := validateOptions(value); err != nil {
		return err
	}
	role, localSTUNPublicIP, peerIP, err := validateDistributedSTUNTopology(value)
	if err != nil {
		return err
	}
	var secondarySTUNIP net.IP
	if role == stunRoleStandalone {
		secondarySTUNIP, err = validateSTUNTopology(value)
		if err != nil {
			return err
		}
	}
	serverLog = newServerLogger(value.verbose)
	if value.fixtureClones < 0 {
		value.fixtureClones = 0
	}
	fixtureHost := value.fixturePeerHost
	if fixtureHost == "" && value.bindHost == "0.0.0.0" {
		fixtureHost = routeAddress(net.IPv4(8, 8, 8, 8)).String()
	}
	var fixture *fixturePeer
	if role != stunRoleSecondary && value.fixturePeerPort != 0 {
		fixture, err = newFixturePeer(value.bindHost, value.fixturePeerPort, fixtureHost)
		if err != nil {
			return err
		}
		fixture.start()
		serverLog.info("fixture peer listening on %s", fixture.address)
	}
	var udp *udpControlServer
	if role == stunRoleStandalone {
		udp, err = newUDPControlServerWithSecondary(value.bindHost, value.stunPort, value.stunSecondaryPort, secondarySTUNIP)
	} else {
		udp, err = newUDPControlServerWithPeer(value.bindHost, value.stunPort, value.stunSecondaryPort, localSTUNPublicIP, peerIP, role == stunRolePrimary)
	}
	if err != nil {
		if fixture != nil {
			fixture.close()
		}
		return err
	}
	var control *stunControlPeer
	if role != stunRoleStandalone {
		control = newSTUNControlPeer(udp.handleSTUNControlCommand)
		udp.setControl(control)
		if role == stunRoleSecondary {
			if err := control.startListener(value.stunControlAddress); err != nil {
				udp.close()
				if fixture != nil {
					fixture.close()
				}
				return err
			}
			serverLog.info("STUN secondary control listening on %s", control.listenerAddress())
		} else {
			if err := control.startDialer(value.stunControlAddress); err != nil {
				udp.close()
				if fixture != nil {
					fixture.close()
				}
				return err
			}
			serverLog.info("STUN primary control dialer targeting %s", value.stunControlAddress)
		}
	}
	plan := planServices(role)
	var tcp *tcpServer
	if plan.authLobby {
		state := newServerState(value.fixtureClones, fixture)
		udp.onBinding = state.noteSTUNBinding
		tcp, err = newTCPServer(value.bindHost, value.tcpPort, state)
		if err != nil {
			udp.close()
			if fixture != nil {
				fixture.close()
			}
			return err
		}
	}
	if tcp != nil && value.statusFile != "" {
		stopStatus := make(chan struct{})
		defer close(stopStatus)
		go runStatusWriter(value.statusFile, tcp.state, control, stopStatus)
	}
	errors := make(chan error, 2)
	if tcp != nil {
		go func() { errors <- tcp.serve() }()
	}
	go func() { errors <- udp.serve() }()
	if tcp != nil {
		serverLog.info("TCP auth/lobby listening on %s", tcp.address())
	}
	serverLog.info("STUN %s listening on %s", role, udp.address())
	if secondary := udp.changedAddress(); secondary != nil {
		serverLog.info("STUN RFC3489 changed address %s", secondary)
	}
	signals := make(chan os.Signal, 1)
	signal.Notify(signals, os.Interrupt, syscall.SIGTERM)
	select {
	case <-signals:
		err = nil
	case err = <-errors:
	}
	signal.Stop(signals)
	udp.close()
	if tcp != nil {
		tcp.close()
	}
	if fixture != nil {
		fixture.close()
	}
	return err
}

func main() {
	if err := run(parseOptions()); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
