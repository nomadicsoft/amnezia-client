// This helper owns only an in-memory IP stack and one transport socket pair.
package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"runtime"
	"sync/atomic"
	"time"

	"github.com/amnezia-vpn/amneziawg-go/v3/conn"
)

type physicalBind struct {
	conn.Bind
	index uint32
	sent  atomic.Bool
}

// Pin the socket before the engine can send even its first handshake.
func (b *physicalBind) Open(port uint16) ([]conn.ReceiveFunc, uint16, error) {
	pin, ok := b.Bind.(conn.BindSocketToInterface)
	if !ok || b.index == 0 {
		return nil, 0, errors.New("cannot bind to ISP interface")
	}
	receivers, actual, err := b.Bind.Open(port)
	if err != nil {
		return nil, 0, err
	}
	if err := pin.BindSocketToInterface4(b.index, false); err != nil {
		b.Close()
		return nil, 0, err
	}
	return receivers, actual, nil
}

func (b *physicalBind) Send(bufs [][]byte, endpoint conn.Endpoint) error {
	if !endpoint.DstIP().Is4() {
		return errors.New("only IPv4 transport is supported")
	}
	err := b.Bind.Send(bufs, endpoint)
	if err == nil {
		b.sent.Store(true)
	}
	return err
}

func main() {
	runtime.GOMAXPROCS(2)
	const maxInput = 64 << 10
	input, err := io.ReadAll(io.LimitReader(os.Stdin, maxInput+1))
	var p profile
	if err != nil || len(input) > maxInput || json.Unmarshal(input, &p) != nil || p.Interface == 0 {
		fmt.Println(unavailable)
		return
	}
	ctx, cancel := context.WithTimeout(context.Background(), 16*time.Second)
	defer cancel()
	bind := &physicalBind{Bind: conn.NewStdNetBind(), index: p.Interface}
	fmt.Println(probe(ctx, p, bind, internetChecks))
}
