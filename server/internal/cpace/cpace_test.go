package cpace

import (
	"bytes"
	"crypto/ecdh"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"strings"
	"testing"
)

type hexBytes []byte

func (h *hexBytes) UnmarshalJSON(data []byte) error {
	var s string
	if err := json.Unmarshal(data, &s); err != nil {
		return err
	}
	b, err := hex.DecodeString(s)
	if err != nil {
		return err
	}
	*h = b
	return nil
}

// vector is the X25519 and SHA-512 test vector of the CPace draft.
type vector struct {
	PRS            hexBytes    `json:"prs"`
	CI             hexBytes    `json:"ci"`
	SID            hexBytes    `json:"sid"`
	Generator      hexBytes    `json:"generator"`
	ScalarA        hexBytes    `json:"scalar_a"`
	ADA            hexBytes    `json:"ad_a"`
	ShareA         hexBytes    `json:"share_a"`
	ScalarB        hexBytes    `json:"scalar_b"`
	ADB            hexBytes    `json:"ad_b"`
	ShareB         hexBytes    `json:"share_b"`
	K              hexBytes    `json:"k"`
	ISK            hexBytes    `json:"isk_ir"`
	InvalidShares  []hexBytes  `json:"invalid_shares"`
	LowOrderScalar hexBytes    `json:"low_order_scalar"`
	NonCanonical   []pointCase `json:"non_canonical"`
}

func loadVector(t *testing.T) vector {
	t.Helper()
	raw, err := os.ReadFile("testdata/x25519_sha512.json")
	if err != nil {
		t.Fatal(err)
	}
	var v vector
	if err := json.Unmarshal(raw, &v); err != nil {
		t.Fatal(err)
	}
	if len(v.ISK) != 64 || len(v.InvalidShares) == 0 || len(v.NonCanonical) == 0 {
		t.Fatalf("test vector is incomplete: isk %d bytes, %d invalid shares", len(v.ISK), len(v.InvalidShares))
	}
	return v
}

func assertHex(t *testing.T, name string, got, want []byte) {
	t.Helper()
	if !bytes.Equal(got, want) {
		t.Errorf("%s = %x, want %x", name, got, want)
	}
}

func TestPrependLen(t *testing.T) {
	cases := []struct {
		in   []byte
		want string
	}{
		{nil, "00"},
		{[]byte("1234"), "0431323334"},
		{make([]byte, 127), "7f" + strings.Repeat("00", 127)},
		{make([]byte, 128), "8001" + strings.Repeat("00", 128)},
	}
	for _, c := range cases {
		if got := hex.EncodeToString(prependLen(c.in)); got != c.want {
			t.Errorf("prependLen(%d bytes) = %s, want %s", len(c.in), got, c.want)
		}
	}
}

func TestLvCat(t *testing.T) {
	got := hex.EncodeToString(lvCat([]byte("1234"), []byte("5"), nil, []byte("678")))
	if want := "043132333401350003363738"; got != want {
		t.Errorf("lvCat = %s, want %s", got, want)
	}
}

func TestGeneratorStringFillsFirstHashBlock(t *testing.T) {
	v := loadVector(t)
	gs := generatorString(v.PRS, v.CI, v.SID)
	if len(gs) < 128 {
		t.Fatalf("generator string is %d bytes", len(gs))
	}
	assertHex(t, "generator string after the first block", gs[128:], lvCat(v.CI, v.SID))
}

func TestVectorGenerator(t *testing.T) {
	v := loadVector(t)
	g, err := generator(v.PRS, v.CI, v.SID)
	if err != nil {
		t.Fatal(err)
	}
	assertHex(t, "generator", g, v.Generator)
}

func TestVectorExchange(t *testing.T) {
	v := loadVector(t)
	a, err := start(v.ScalarA, v.PRS, v.CI, v.SID)
	if err != nil {
		t.Fatal(err)
	}
	b, err := start(v.ScalarB, v.PRS, v.CI, v.SID)
	if err != nil {
		t.Fatal(err)
	}
	assertHex(t, "share of A", a.Share(), v.ShareA)
	assertHex(t, "share of B", b.Share(), v.ShareB)

	k, err := scalarMult(a.scalar, v.ShareB)
	if err != nil {
		t.Fatal(err)
	}
	assertHex(t, "K", k, v.K)

	iskA, err := a.Finish(Initiator, v.ADA, b.Share(), v.ADB)
	if err != nil {
		t.Fatal(err)
	}
	iskB, err := b.Finish(Responder, v.ADB, a.Share(), v.ADA)
	if err != nil {
		t.Fatal(err)
	}
	assertHex(t, "ISK of the initiator", iskA, v.ISK)
	assertHex(t, "ISK of the responder", iskB, v.ISK)
}

func TestLowOrderSharesAreRejected(t *testing.T) {
	v := loadVector(t)
	a, err := start(v.ScalarA, v.PRS, v.CI, v.SID)
	if err != nil {
		t.Fatal(err)
	}
	for i, share := range v.InvalidShares {
		if _, err := a.Finish(Initiator, v.ADA, share, v.ADB); !errors.Is(err, ErrInvalidShare) {
			t.Errorf("invalid share %d (%x): err = %v, want ErrInvalidShare", i, share, err)
		}
	}
}

func TestWrongLengthShareIsRejected(t *testing.T) {
	v := loadVector(t)
	a, err := start(v.ScalarA, v.PRS, v.CI, v.SID)
	if err != nil {
		t.Fatal(err)
	}
	for _, share := range [][]byte{nil, v.ShareB[:31], append(bytes.Clone(v.ShareB), 0)} {
		if _, err := a.Finish(Initiator, v.ADA, share, v.ADB); !errors.Is(err, ErrInvalidShare) {
			t.Errorf("share of %d bytes: err = %v, want ErrInvalidShare", len(share), err)
		}
	}
}

func TestUnknownRole(t *testing.T) {
	v := loadVector(t)
	a, err := start(v.ScalarA, v.PRS, v.CI, v.SID)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := a.Finish(Role(0), v.ADA, v.ShareB, v.ADB); err == nil {
		t.Error("Finish accepted an unknown role")
	}
}

// run performs a whole exchange with fresh randomness and returns both keys.
func run(t *testing.T, prsA, prsB, ci, sid []byte) (iskA, iskB []byte) {
	t.Helper()
	a, err := Start(rand.Reader, prsA, ci, sid)
	if err != nil {
		t.Fatal(err)
	}
	b, err := Start(rand.Reader, prsB, ci, sid)
	if err != nil {
		t.Fatal(err)
	}
	iskA, err = a.Finish(Initiator, []byte("a"), b.Share(), []byte("b"))
	if err != nil {
		t.Fatal(err)
	}
	iskB, err = b.Finish(Responder, []byte("b"), a.Share(), []byte("a"))
	if err != nil {
		t.Fatal(err)
	}
	return iskA, iskB
}

func TestSamePasswordGivesSameKey(t *testing.T) {
	iskA, iskB := run(t, []byte("secret"), []byte("secret"), []byte("ci"), []byte("sid"))
	if len(iskA) != 64 || !bytes.Equal(iskA, iskB) {
		t.Errorf("keys differ: %x and %x", iskA, iskB)
	}
}

func TestDifferentPasswordsGiveDifferentKeys(t *testing.T) {
	iskA, iskB := run(t, []byte("secret"), []byte("Secret"), []byte("ci"), []byte("sid"))
	if bytes.Equal(iskA, iskB) {
		t.Error("different passwords produced the same key")
	}
}

func TestStartUsesFreshRandomness(t *testing.T) {
	a, err := Start(rand.Reader, []byte("secret"), nil, nil)
	if err != nil {
		t.Fatal(err)
	}
	b, err := Start(rand.Reader, []byte("secret"), nil, nil)
	if err != nil {
		t.Fatal(err)
	}
	if bytes.Equal(a.Share(), b.Share()) {
		t.Error("two exchanges produced the same share")
	}
}

func TestStartFailsWithoutRandomness(t *testing.T) {
	if _, err := Start(bytes.NewReader(make([]byte, 5)), []byte("secret"), nil, nil); err == nil {
		t.Error("Start succeeded with a short random source")
	}
}

// pointCase is a share with bit 255 set and the result X25519 must produce for it.
type pointCase struct {
	U hexBytes `json:"u"`
	Q hexBytes `json:"q"`
}

// Bit 255 of a share is ignored, so shares that have it set are ordinary points and
// must give the results listed in the draft. The low-order points must fail.
func TestNonCanonicalAndLowOrderPoints(t *testing.T) {
	v := loadVector(t)
	scalar, err := ecdh.X25519().NewPrivateKey(v.LowOrderScalar)
	if err != nil {
		t.Fatal(err)
	}
	for i, c := range v.NonCanonical {
		got, err := scalarMult(scalar, c.U)
		if err != nil {
			t.Errorf("point %d (%x): %v", i, c.U, err)
			continue
		}
		assertHex(t, fmt.Sprintf("result for point %d", i), got, c.Q)
	}
	for i, share := range v.InvalidShares {
		if _, err := scalarMult(scalar, share); err == nil {
			t.Errorf("low-order point %d (%x) was accepted", i, share)
		}
	}
}
