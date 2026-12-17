package main

import (
	"context"
	"crypto/ecdh"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"github.com/amnezia-vpn/amneziawg-go/v3/conn"
	"github.com/amnezia-vpn/amneziawg-go/v3/device"
	"github.com/amnezia-vpn/amneziawg-go/v3/tun/netstack"
	"golang.org/x/net/dns/dnsmessage"
)

// The fixture uses real loopback UDP. With no host-interface changes to track,
// it does not need the Linux route monitor used by the desktop transport.
type loopbackBind struct{ conn.Bind }

var serverIP = netip.MustParseAddr("10.77.0.1")
var clientIP = netip.MustParseAddr("10.77.0.2")

func newKey(t *testing.T) *ecdh.PrivateKey {
	t.Helper()
	key, err := ecdh.X25519().GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	return key
}

func newDevice(t *testing.T, local netip.Addr, dns []netip.Addr, settings string) (*device.Device, *netstack.Net) {
	t.Helper()
	tun, stack, err := netstack.CreateNetTUN([]netip.Addr{local}, dns, 1376)
	if err != nil {
		t.Fatal(err)
	}
	dev := device.NewDevice(tun, loopbackBind{conn.NewStdNetBind()}, device.NewLogger(device.LogLevelSilent, ""))
	t.Cleanup(dev.Close)
	if err := dev.IpcSet(settings); err != nil {
		t.Fatalf("fixture settings: %v", err)
	}
	if err := dev.Up(); err != nil {
		t.Fatalf("fixture transport: %v", err)
	}
	return dev, stack
}

type peerFixture struct {
	profile      profile
	stack        *netstack.Net
	answerDNS    atomic.Bool
	dropFirstDNS atomic.Bool
	https        atomic.Pointer[string]
	checks       checks
}

func newPeer(t *testing.T) *peerFixture {
	t.Helper()
	serverKey, clientKey := newKey(t), newKey(t)
	headerKey := newKey(t).Bytes()
	options := "jc=1\njmin=12\njmax=24\ns1=24\ns2=40\nh1=34001\nh2=34002\nh3=34003\nh4=34004\n"
	options += fmt.Sprintf("s3=32\ns4=16\nheader_protection_key=%x\ncontent_padding_addition=10-100\nrandom_trailers=1\n", headerKey)
	settings := fmt.Sprintf("private_key=%x\n%spublic_key=%x\nallowed_ip=%s/32\n", serverKey.Bytes(), options, clientKey.PublicKey().Bytes(), clientIP)
	dev, stack := newDevice(t, serverIP, nil, settings)
	state, err := dev.IpcGet()
	if err != nil {
		t.Fatal("could not read fixture port")
	}
	var port string
	for _, line := range strings.Split(state, "\n") {
		if value, ok := strings.CutPrefix(line, "listen_port="); ok {
			port = value
		}
	}
	if port == "" || port == "0" {
		t.Fatal("fixture has no UDP port")
	}
	f := &peerFixture{stack: stack, profile: profile{
		Endpoint: "127.0.0.1:" + port, Address: clientIP.String(), DNS: []string{serverIP.String()}, MTU: 1376,
		PrivateKey: base64.StdEncoding.EncodeToString(clientKey.Bytes()),
		PublicKey:  base64.StdEncoding.EncodeToString(serverKey.PublicKey().Bytes()),
		AllowedIPs: []string{"0.0.0.0/0", "::/0"},
		Options: map[string]string{
			"Jc": "1", "Jmin": "12", "Jmax": "24", "S1": "24", "S2": "40", "S3": "32", "S4": "16",
			"H1": "34001", "H2": "34002", "H3": "34003", "H4": "34004",
			"HeaderProtectionKey":    base64.StdEncoding.EncodeToString(headerKey),
			"ContentPaddingAddition": "10-100", "RandomTrailers": "on",
		},
	}}
	f.answerDNS.Store(true)
	ok := "ok\n"
	f.https.Store(&ok)
	dns, err := stack.ListenUDPAddrPort(netip.AddrPortFrom(serverIP, 53))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { dns.Close() })
	go func() {
		var buf [1500]byte
		for {
			n, from, err := dns.ReadFrom(buf[:])
			if err != nil {
				return
			}
			var msg dnsmessage.Message
			if !f.answerDNS.Load() || msg.Unpack(buf[:n]) != nil || len(msg.Questions) != 1 || f.dropFirstDNS.Swap(false) {
				continue
			}
			msg.Header.Response = true
			msg.Answers = []dnsmessage.Resource{{Header: dnsmessage.ResourceHeader{Name: msg.Questions[0].Name, Class: dnsmessage.ClassINET}, Body: &dnsmessage.AResource{A: serverIP.As4()}}}
			reply, err := msg.Pack()
			if err == nil {
				dns.WriteTo(reply, from)
			}
		}
	}()
	listener, err := stack.ListenTCPAddrPort(netip.AddrPortFrom(serverIP, 443))
	if err != nil {
		t.Fatal(err)
	}
	server := httptest.NewUnstartedServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		response := f.https.Load()
		if response == nil {
			<-r.Context().Done()
			return
		}
		if r.URL.Path == "/redirect" {
			http.Redirect(w, r, "/success", http.StatusFound)
			return
		}
		io.WriteString(w, *response)
	}))
	server.Listener.Close()
	server.Listener = listener
	server.StartTLS()
	t.Cleanup(server.Close)
	roots := x509.NewCertPool()
	roots.AddCert(server.Certificate())
	f.checks = checks{targets: []target{{"example.com", "/success", ok}}, port: "443", perTarget: 1500 * time.Millisecond, tlsConfig: &tls.Config{RootCAs: roots}}
	return f
}

func TestIsolatedProbeWhileConnected(t *testing.T) {
	// Both networks use the same internal addresses. A successful lookup or page
	// on the active peer must never turn a broken candidate green.
	active := newPeer(t)
	config, err := active.profile.config()
	if err != nil {
		t.Fatal(err)
	}
	_, main := newDevice(t, clientIP, []netip.Addr{serverIP}, config)
	echo, err := active.stack.ListenTCPAddrPort(netip.AddrPortFrom(serverIP, 8077))
	if err != nil {
		t.Fatal(err)
	}
	defer echo.Close()
	go func() {
		c, err := echo.Accept()
		if err == nil {
			defer c.Close()
			io.Copy(c, c)
		}
	}()
	ctx, cancel := context.WithTimeout(context.Background(), 8*time.Second)
	defer cancel()
	stream, err := main.DialContext(ctx, "tcp4", net.JoinHostPort(serverIP.String(), "8077"))
	if err != nil {
		t.Fatal(err)
	}
	defer stream.Close()
	rows := []struct {
		name, want string
		change     func(*peerFixture, *profile, *checks)
	}{
		{"healthy", working, func(*peerFixture, *profile, *checks) {}},
		{"first DNS reply lost", working, func(candidate *peerFixture, _ *profile, _ *checks) { candidate.dropFirstDNS.Store(true) }},
		{"wrong content", httpsFailed, func(candidate *peerFixture, _ *profile, _ *checks) { s := "captive portal"; candidate.https.Store(&s) }},
		{"redirect", httpsFailed, func(_ *peerFixture, _ *profile, c *checks) { c.targets[0].path = "/redirect" }},
		{"second target succeeds", working, func(_ *peerFixture, _ *profile, c *checks) {
			second := c.targets[0]
			c.targets[0].path = "/redirect"
			c.targets = append(c.targets, second)
		}},
		{"untrusted certificate", httpsFailed, func(_ *peerFixture, _ *profile, c *checks) { c.tlsConfig = &tls.Config{RootCAs: x509.NewCertPool()} }},
		{"stalled HTTPS", httpsFailed, func(candidate *peerFixture, _ *profile, _ *checks) { candidate.https.Store(nil) }},
		{"silent DNS", dnsFailed, func(candidate *peerFixture, _ *profile, _ *checks) { candidate.answerDNS.Store(false) }},
		{"no handshake", noHandshake, func(_ *peerFixture, p *profile, _ *checks) {
			p.PublicKey = base64.StdEncoding.EncodeToString(newKey(t).PublicKey().Bytes())
		}},
	}
	for _, row := range rows {
		t.Run(row.name, func(t *testing.T) {
			candidate := newPeer(t)
			p, c := candidate.profile, candidate.checks
			row.change(candidate, &p, &c)
			finished := make(chan string, 1)
			go func() { finished <- probe(context.Background(), p, loopbackBind{conn.NewStdNetBind()}, c) }()
			end := time.After(5 * time.Second)
			for {
				stream.SetDeadline(time.Now().Add(time.Second))
				if _, err := stream.Write([]byte("A")); err != nil {
					t.Fatal(err)
				}
				var echo [1]byte
				if _, err := io.ReadFull(stream, echo[:]); err != nil || echo[0] != 'A' {
					t.Fatalf("active stream interrupted: %v", err)
				}
				select {
				case got := <-finished:
					if got != row.want {
						t.Fatalf("got %s, want %s", got, row.want)
					}
					return
				case <-end:
					t.Fatal("candidate exceeded deadline")
				case <-time.After(20 * time.Millisecond):
				}
			}
		})
	}
}

// The fixture sends real UDP on loopback when the simulated OS accepts a write.
type testInterfaceBind struct {
	conn.Bind
	reject bool
}

func (b testInterfaceBind) BindSocketToInterface4(uint32, bool) error { return nil }
func (b testInterfaceBind) BindSocketToInterface6(uint32, bool) error { return nil }
func (b testInterfaceBind) Send(bufs [][]byte, endpoint conn.Endpoint) error {
	if b.reject {
		return errors.New("test socket denied")
	}
	return b.Bind.Send(bufs, endpoint)
}

func TestSilentPeerAndLocalSendFailure(t *testing.T) {
	f := newPeer(t)
	f.profile.PublicKey = base64.StdEncoding.EncodeToString(newKey(t).PublicKey().Bytes())
	f.checks.perTarget = 600 * time.Millisecond
	for _, row := range []struct {
		reject bool
		want   string
	}{{true, localSendFailed}, {false, noHandshake}} {
		bind := &physicalBind{Bind: testInterfaceBind{conn.NewStdNetBind(), row.reject}, index: 1}
		if got := probe(context.Background(), f.profile, bind, f.checks); got != row.want {
			t.Fatalf("local send rejected=%t: got %s, want %s", row.reject, got, row.want)
		}
	}
}

func TestRejectUnsafeProfile(t *testing.T) {
	key := base64.StdEncoding.EncodeToString(newKey(t).Bytes())
	base := profile{PrivateKey: key, PublicKey: key, MTU: 1376, Endpoint: "192.0.2.1:1234", AllowedIPs: []string{"0.0.0.0/0"}}
	for _, change := range []func(*profile){
		func(p *profile) { p.Endpoint = "example.com:1234" }, func(p *profile) { p.Endpoint = "[::1]:1234" },
		func(p *profile) {
			p.Options = map[string]string{"Jc": "1\npublic_key=" + hex.EncodeToString(make([]byte, 32))}
		},
		func(p *profile) { p.AllowedIPs = []string{"10.0.0.0/8"} }, func(p *profile) { p.PublicKey = "bad" },
		func(p *profile) { p.Options = map[string]string{"listen_port": "1234"} },
	} {
		p := base
		change(&p)
		if _, err := p.config(); err == nil {
			t.Fatal("accepted unsupported profile")
		}
	}
}
