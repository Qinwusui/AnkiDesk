// Test-only independent Go peer for CPace. Never uses an installed account.
package main

import (
	"bytes"
	"crypto/rand"
	"crypto/sha512"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"github.com/Qinwusui/AnkiDesk/server/internal/cpace"
	"os"
)

func main() {
	var sid, controller, host, first, second = "file-stream:e09c3386-eb60-44dd-aa17-fad875207c5b", "20d579a4-0eca-406f-981a-720f60bf046b", "7c137a8f-1f92-4674-9495-bc870b80fe47", "aa", "bb"
	for i := 0; i < 31; i++ {
		first += ":18"
		second += ":24"
	}
	var ci []byte
	for _, s := range []string{sid, controller, host, first, second} {
		ci = binary.AppendUvarint(ci, uint64(len(s)))
		ci = append(ci, s...)
	}
	type vector struct{ Prs, Scalar, Share, Send, Receive string }
	var out []vector
	for _, n := range []int{1, 8, 16, 32, 63, 100, 116, 117, 118, 127, 128, 129, 255, 512} {
		for i := 0; i < 5; i++ {
			prs, scalar := make([]byte, n), make([]byte, 32)
			if _, e := rand.Read(prs); e != nil {
				panic(e)
			}
			if _, e := rand.Read(scalar); e != nil {
				panic(e)
			}
			a, e := cpace.Start(bytes.NewReader(scalar), prs, ci, []byte(sid))
			if e != nil {
				panic(e)
			}
			b, e := cpace.Start(rand.Reader, prs, ci, []byte(sid))
			if e != nil {
				panic(e)
			}
			key, e := b.Finish(cpace.Responder, nil, a.Share(), nil)
			if e != nil {
				panic(e)
			}
			proof := func(role string) string {
				h := sha512.New()
				h.Write([]byte("ankidesk-cpace-" + role))
				h.Write(key)
				h.Write(ci)
				return hex.EncodeToString(h.Sum(nil))
			}
			out = append(out, vector{hex.EncodeToString(prs), hex.EncodeToString(scalar), hex.EncodeToString(b.Share()), proof("initiator"), proof("responder")})
		}
	}
	if err := json.NewEncoder(os.Stdout).Encode(out); err != nil {
		fmt.Fprintln(os.Stderr, "encode failed")
		os.Exit(1)
	}
}
