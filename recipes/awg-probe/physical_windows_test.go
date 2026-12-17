package main

import (
	"context"
	"net"
	"testing"
	"time"

	"github.com/amnezia-vpn/amneziawg-go/v3/conn"
)

// Exercise the real Windows IP_UNICAST_IF socket option with a local peer.
func TestWindowsPinnedTransport(t *testing.T) {
	interfaces, err := net.Interfaces()
	if err != nil {
		t.Fatal(err)
	}
	for _, iface := range interfaces {
		if iface.Flags&net.FlagLoopback == 0 {
			continue
		}
		f := newPeer(t)
		ctx, cancel := context.WithTimeout(context.Background(), 8*time.Second)
		defer cancel()
		if got := probe(ctx, f.profile, &physicalBind{Bind: conn.NewStdNetBind(), index: uint32(iface.Index)}, f.checks); got != working {
			t.Fatalf("pinned loopback probe: got %s", got)
		}
		if got := probe(ctx, f.profile, &physicalBind{Bind: conn.NewStdNetBind()}, f.checks); got != unavailable {
			t.Fatalf("missing interface: got %s", got)
		}
		return
	}
	t.Fatal("missing Windows loopback interface")
}
