package main

import (
	"context"
	"crypto/tls"
	"errors"
	"io"
	"net"
	"net/http"
	"net/netip"
	"strings"
	"time"

	"github.com/amnezia-vpn/amneziawg-go/v3/conn"
	"github.com/amnezia-vpn/amneziawg-go/v3/device"
	"github.com/amnezia-vpn/amneziawg-go/v3/tun/netstack"
)

const (
	working         = "working"
	noHandshake     = "no_handshake"
	localSendFailed = "local_send_failed"
	dnsFailed       = "dns_failed"
	httpsFailed     = "https_failed"
	unavailable     = "unavailable"
)

type target struct{ host, path, body string }
type checks struct {
	targets   []target
	port      string
	perTarget time.Duration
	tlsConfig *tls.Config
}

var internetChecks = checks{
	targets: []target{
		{"detectportal.firefox.com", "/success.txt", "success\n"},
		{"www.apple.com", "/library/test/success.html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>"},
	},
	port: "443", perTarget: 8 * time.Second,
}

func probe(ctx context.Context, p profile, bind conn.Bind, checks checks) string {
	config, err := p.config()
	if err != nil {
		return unavailable
	}
	local, err := netip.ParseAddr(p.Address)
	if err != nil || !local.Is4() || local.IsUnspecified() || local.IsLoopback() {
		return unavailable
	}
	var resolvers []netip.Addr
	for _, value := range p.DNS {
		if value == "" {
			continue
		}
		ip, err := netip.ParseAddr(value)
		if err == nil && ip.Is4() && !ip.IsUnspecified() && !ip.IsLoopback() && ip != local {
			resolvers = append(resolvers, ip)
		}
	}
	if len(resolvers) == 0 {
		return unavailable
	}
	tun, stack, err := netstack.CreateNetTUN([]netip.Addr{local}, resolvers, p.MTU)
	if err != nil {
		return unavailable
	}
	dev := device.NewDevice(tun, bind, device.NewLogger(device.LogLevelSilent, ""))
	defer dev.Close()
	if dev.IpcSet(config) != nil || dev.Up() != nil {
		return unavailable
	}

	resolved := false
	for _, dest := range checks.targets {
		attempt, cancel := context.WithTimeout(ctx, checks.perTarget)
		addresses, err := lookupThroughTunnel(attempt, stack, dest.host, checks.perTarget)
		if err == nil && len(addresses) > 0 {
			resolved = true
			for _, addr := range addresses {
				if contentMatches(attempt, stack, addr, dest, checks) {
					cancel()
					return working
				}
			}
		}
		cancel()
		if ctx.Err() != nil {
			break
		}
	}
	if resolved {
		return httpsFailed
	}
	// The UAPI snapshot stays inside this process. Only the outcome leaves it.
	state, err := dev.IpcGet()
	if err != nil {
		return unavailable
	}
	for _, line := range strings.Split(state, "\n") {
		if s, found := strings.CutPrefix(line, "last_handshake_time_sec="); found && s != "0" {
			return dnsFailed
		}
	}
	if physical, ok := bind.(*physicalBind); ok && !physical.sent.Load() {
		return localSendFailed
	}
	return noHandshake
}

func lookupThroughTunnel(ctx context.Context, stack *netstack.Net, host string, budget time.Duration) ([]string, error) {
	wait := min(300*time.Millisecond, budget/12)
	for i := 0; i < 3; i++ {
		lookup, cancel := context.WithTimeout(ctx, wait)
		addresses, err := stack.LookupContextHost(lookup, host)
		cancel()
		var timeout net.Error
		if err == nil || ctx.Err() != nil || !errors.As(err, &timeout) || !timeout.Timeout() {
			return addresses, err
		}
		wait *= 2
	}
	return stack.LookupContextHost(ctx, host)
}

func contentMatches(ctx context.Context, stack *netstack.Net, addr string, dest target, checks checks) bool {
	ip, err := netip.ParseAddr(addr)
	if err != nil || !ip.Is4() || ip.IsLoopback() || ip.IsUnspecified() {
		return false
	}
	transport := &http.Transport{
		TLSClientConfig:   checks.tlsConfig,
		DisableKeepAlives: true,
		DialContext: func(ctx context.Context, _, _ string) (net.Conn, error) {
			return stack.DialContext(ctx, "tcp4", net.JoinHostPort(addr, checks.port))
		},
	}
	defer transport.CloseIdleConnections()
	client := http.Client{Transport: transport, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	req, err := http.NewRequestWithContext(ctx, "GET", "https://"+dest.host+dest.path, nil)
	if err != nil {
		return false
	}
	res, err := client.Do(req)
	if err != nil {
		return false
	}
	defer res.Body.Close()
	if res.StatusCode != http.StatusOK {
		return false
	}
	body, err := io.ReadAll(io.LimitReader(res.Body, int64(len(dest.body)+1)))
	return err == nil && string(body) == dest.body
}
