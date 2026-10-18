package main

import "net"

func cloneIP(ip net.IP) net.IP {
	if ip == nil {
		return nil
	}
	return append(net.IP(nil), ip...)
}

func cloneUDPAddress(address *net.UDPAddr) *net.UDPAddr {
	if address == nil {
		return nil
	}
	return &net.UDPAddr{IP: cloneIP(address.IP), Port: address.Port, Zone: address.Zone}
}

func sameEndpoint(left, right *net.UDPAddr) bool {
	return left != nil && right != nil && left.Port == right.Port && left.IP.Equal(right.IP)
}

func routeAddress(peerIP net.IP) net.IP {
	connection, err := net.DialUDP("udp4", nil, &net.UDPAddr{IP: peerIP, Port: 9})
	if err != nil {
		return net.IPv4(127, 0, 0, 1)
	}
	defer connection.Close()
	return cloneIP(connection.LocalAddr().(*net.UDPAddr).IP)
}
