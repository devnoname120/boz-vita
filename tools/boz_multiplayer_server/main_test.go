package main

import (
	"net"
	"testing"
)

func TestValidateOptionsRejectsPositionalArguments(t *testing.T) {
	err := validateOptions(options{
		bindHost:  "127.0.0.1",
		tcpPort:   3074,
		stunPort:  3478,
		extraArgs: []string{"unexpected"},
	})
	if err == nil {
		t.Fatal("positional argument was accepted")
	}
}

func TestPlanServicesLimitsAuthLobbyToPrimaryRoles(t *testing.T) {
	tests := []struct {
		name string
		role stunRole
		want servicePlan
	}{
		{"standalone", stunRoleStandalone, servicePlan{authLobby: true}},
		{"primary", stunRolePrimary, servicePlan{authLobby: true}},
		{"secondary", stunRoleSecondary, servicePlan{}},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			if got := planServices(test.role); got != test.want {
				t.Fatalf("plan=%+v want=%+v", got, test.want)
			}
		})
	}
}

func TestValidateSTUNTopology(t *testing.T) {
	tests := []struct {
		name    string
		options options
		wantErr bool
		wantIP  net.IP
	}{
		{
			name: "disabled",
			options: options{
				bindHost: "0.0.0.0",
			},
		},
		{
			name: "wildcard primary",
			options: options{
				bindHost:        "0.0.0.0",
				stunSecondaryIP: "198.51.100.11",
			},
			wantErr: true,
		},
		{
			name: "same addresses",
			options: options{
				bindHost:        "198.51.100.10",
				stunSecondaryIP: "198.51.100.10",
			},
			wantErr: true,
		},
		{
			name: "same ports",
			options: options{
				bindHost:          "198.51.100.10",
				stunPort:          3478,
				stunSecondaryIP:   "198.51.100.11",
				stunSecondaryPort: 3478,
			},
			wantErr: true,
		},
		{
			name: "two public addresses",
			options: options{
				bindHost:          "198.51.100.10",
				stunPort:          3478,
				stunSecondaryIP:   "198.51.100.11",
				stunSecondaryPort: 3479,
			},
			wantIP: net.IPv4(198, 51, 100, 11),
		},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			got, err := validateSTUNTopology(test.options)
			if (err != nil) != test.wantErr {
				t.Fatalf("error=%v wantErr=%t", err, test.wantErr)
			}
			if test.wantIP != nil && !got.Equal(test.wantIP) {
				t.Fatalf("secondary IP=%s want=%s", got, test.wantIP)
			}
		})
	}
}

func TestValidateDistributedSTUNTopology(t *testing.T) {
	tests := []struct {
		name      string
		options   options
		wantRole  stunRole
		wantLocal net.IP
		wantPeer  net.IP
		wantErr   bool
	}{
		{
			name: "primary",
			options: options{
				bindHost:           "198.51.100.10",
				stunPort:           3478,
				stunSecondaryPort:  3479,
				stunRole:           "primary",
				stunPeerIP:         "198.51.100.11",
				stunControlAddress: "127.0.0.1:3490",
			},
			wantRole:  stunRolePrimary,
			wantLocal: net.IPv4(198, 51, 100, 10),
			wantPeer:  net.IPv4(198, 51, 100, 11),
		},
		{
			name: "secondary",
			options: options{
				bindHost:           "198.51.100.11",
				stunPort:           3478,
				stunSecondaryPort:  3479,
				stunRole:           "secondary",
				stunPeerIP:         "198.51.100.10",
				stunControlAddress: "127.0.0.1:3490",
			},
			wantRole:  stunRoleSecondary,
			wantLocal: net.IPv4(198, 51, 100, 11),
			wantPeer:  net.IPv4(198, 51, 100, 10),
		},
		{
			name: "wildcard bridge bind with public address",
			options: options{
				bindHost:           "0.0.0.0",
				stunPublicIP:       "198.51.100.10",
				stunPort:           3478,
				stunSecondaryPort:  3479,
				stunRole:           "primary",
				stunPeerIP:         "198.51.100.11",
				stunControlAddress: "127.0.0.1:3490",
			},
			wantRole:  stunRolePrimary,
			wantLocal: net.IPv4(198, 51, 100, 10),
			wantPeer:  net.IPv4(198, 51, 100, 11),
		},
		{
			name: "standalone with peer",
			options: options{
				stunRole:   "standalone",
				stunPeerIP: "198.51.100.11",
			},
			wantErr: true,
		},
		{
			name: "unknown role",
			options: options{
				stunRole: "unexpected",
			},
			wantErr: true,
		},
		{
			name: "wildcard distributed bind without public address",
			options: options{
				bindHost:           "0.0.0.0",
				stunPort:           3478,
				stunSecondaryPort:  3479,
				stunRole:           "primary",
				stunPeerIP:         "198.51.100.11",
				stunControlAddress: "127.0.0.1:3490",
			},
			wantErr: true,
		},
		{
			name: "peer matches public address",
			options: options{
				bindHost:           "0.0.0.0",
				stunPublicIP:       "198.51.100.10",
				stunPort:           3478,
				stunSecondaryPort:  3479,
				stunRole:           "primary",
				stunPeerIP:         "198.51.100.10",
				stunControlAddress: "127.0.0.1:3490",
			},
			wantErr: true,
		},
		{
			name: "public control address",
			options: options{
				bindHost:           "198.51.100.10",
				stunPort:           3478,
				stunSecondaryPort:  3479,
				stunRole:           "primary",
				stunPeerIP:         "198.51.100.11",
				stunControlAddress: "0.0.0.0:3490",
			},
			wantErr: true,
		},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			role, local, peer, err := validateDistributedSTUNTopology(test.options)
			if (err != nil) != test.wantErr {
				t.Fatalf("error=%v wantErr=%t", err, test.wantErr)
			}
			if err == nil && (role != test.wantRole || (test.wantLocal != nil && !local.Equal(test.wantLocal)) || (test.wantPeer != nil && !peer.Equal(test.wantPeer))) {
				t.Fatalf("role=%q local=%s peer=%s wantRole=%q wantLocal=%s wantPeer=%s", role, local, peer, test.wantRole, test.wantLocal, test.wantPeer)
			}
		})
	}
}
