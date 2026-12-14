package main

import (
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"net/netip"
	"strings"
)

type profile struct {
	Interface  uint32
	Endpoint   string
	Address    string
	DNS        []string
	MTU        int
	PrivateKey string
	PublicKey  string
	PSK        string
	AllowedIPs []string
	Options    map[string]string
}

var awgOptions = map[string]string{
	"Jc": "jc", "Jmin": "jmin", "Jmax": "jmax",
	"S1": "s1", "S2": "s2", "S3": "s3", "S4": "s4",
	"H1": "h1", "H2": "h2", "H3": "h3", "H4": "h4",
	"I1": "i1", "I2": "i2", "I3": "i3", "I4": "i4", "I5": "i5",
	"HeaderProtectionKey": "header_protection_key", "ContentPaddingAddition": "content_padding_addition",
	"RekeyAfterTime": "rekey_after_time", "RekeyTimeout": "rekey_timeout", "RejectAfterTime": "reject_after_time",
	"KeepaliveTimeout": "keepalive_timeout", "MaxHandshakeAttempts": "max_handshake_attempts",
	"RandomTrailers": "random_trailers", "DisableCookies": "disable_cookies",
}

var errProfile = errors.New("unsupported profile")

func keyHex(value string) (string, error) {
	key, err := base64.StdEncoding.DecodeString(value)
	if err != nil || len(key) != 32 {
		return "", errProfile
	}
	return hex.EncodeToString(key), nil
}

func (p profile) config() (string, error) {
	endpoint, err := netip.ParseAddrPort(p.Endpoint)
	if err != nil || !endpoint.Addr().Is4() || endpoint.Port() == 0 || p.MTU < 576 || p.MTU > 65535 {
		return "", errProfile
	}
	private, err := keyHex(p.PrivateKey)
	if err != nil {
		return "", err
	}
	public, err := keyHex(p.PublicKey)
	if err != nil {
		return "", err
	}
	var conf strings.Builder
	fmt.Fprintf(&conf, "private_key=%s\n", private)
	for name, value := range p.Options {
		field, ok := awgOptions[name]
		if !ok || strings.ContainsAny(value, "\r\n\x00") {
			return "", errProfile
		}
		if name == "RandomTrailers" || name == "DisableCookies" {
			switch strings.ToLower(strings.TrimSpace(value)) {
			case "yes", "on", "true", "t", "1":
				value = "1"
			case "no", "off", "false", "f", "0":
				value = "0"
			default:
				return "", errProfile
			}
		}
		if name == "HeaderProtectionKey" {
			value, err = keyHex(value)
			if err != nil {
				return "", err
			}
		}
		fmt.Fprintf(&conf, "%s=%s\n", field, value)
	}
	fmt.Fprintf(&conf, "public_key=%s\nendpoint=%s\n", public, endpoint)
	if p.PSK != "" {
		key, err := keyHex(p.PSK)
		if err != nil {
			return "", err
		}
		fmt.Fprintf(&conf, "preshared_key=%s\n", key)
	}
	hasDefault := false
	for _, value := range p.AllowedIPs {
		prefix, err := netip.ParsePrefix(value)
		if err != nil {
			return "", errProfile
		}
		if prefix.Addr().Is4() {
			fmt.Fprintf(&conf, "allowed_ip=%s\n", prefix.Masked())
			hasDefault = hasDefault || prefix.Bits() == 0
		}
	}
	if !hasDefault {
		return "", errProfile
	}
	return conf.String(), nil
}
