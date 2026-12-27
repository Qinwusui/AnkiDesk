// Package cpace implements the CPace balanced password-authenticated key exchange
// with the X25519 group and SHA-512, in initiator-responder mode, as specified in
// draft-irtf-cfrg-cpace.
//
// Both parties derive the same 64-byte key only if they used the same password
// related string. Someone who relays or observes the messages learns nothing that
// allows testing password guesses offline.
package cpace

import (
	"bytes"
	"crypto/ecdh"
	"crypto/sha512"
	"encoding/binary"
	"errors"
	"fmt"
	"io"

	"filippo.io/edwards25519/field"
)

const (
	dsi       = "CPace255"
	dsiISK    = "CPace255_ISK"
	shareSize = 32
	// curveA is the coefficient A of Curve25519 in Montgomery form.
	curveA = 486662
)

// ErrInvalidShare reports a peer share that is malformed or a low-order point.
// The exchange must be aborted.
var ErrInvalidShare = errors.New("cpace: invalid peer share")

// Role says which side of the exchange the caller is. It fixes the order of the
// two shares in the transcript.
type Role int

// The two roles of the initiator-responder mode.
const (
	Initiator Role = iota + 1
	Responder
)

// Exchange is one run of the protocol for one party.
type Exchange struct {
	scalar *ecdh.PrivateKey
	share  []byte
	sid    []byte
}

// Start begins an exchange. prs is the password related string, ci the channel
// identifier and sid the session identifier; both parties must use equal values.
func Start(random io.Reader, prs, ci, sid []byte) (*Exchange, error) {
	scalar := make([]byte, shareSize)
	if _, err := io.ReadFull(random, scalar); err != nil {
		return nil, fmt.Errorf("cpace: reading randomness: %w", err)
	}
	return start(scalar, prs, ci, sid)
}

func start(scalar, prs, ci, sid []byte) (*Exchange, error) {
	g, err := generator(prs, ci, sid)
	if err != nil {
		return nil, err
	}
	priv, err := ecdh.X25519().NewPrivateKey(scalar)
	if err != nil {
		return nil, fmt.Errorf("cpace: scalar: %w", err)
	}
	share, err := scalarMult(priv, g)
	if err != nil {
		return nil, fmt.Errorf("cpace: computing share: %w", err)
	}
	return &Exchange{scalar: priv, share: share, sid: bytes.Clone(sid)}, nil
}

// Share returns the 32-byte message to send to the peer.
func (e *Exchange) Share() []byte {
	return bytes.Clone(e.share)
}

// Finish computes the 64-byte session key from the peer's share. ownAD and peerAD
// are the associated data each party sent along with its share. It returns
// ErrInvalidShare if the peer's share must be rejected.
func (e *Exchange) Finish(role Role, ownAD, peerShare, peerAD []byte) ([]byte, error) {
	own := lvCat(e.share, ownAD)
	peer := lvCat(peerShare, peerAD)
	var transcript []byte
	switch role {
	case Initiator:
		transcript = append(own, peer...)
	case Responder:
		transcript = append(peer, own...)
	default:
		return nil, fmt.Errorf("cpace: unknown role %d", role)
	}

	k, err := scalarMult(e.scalar, peerShare)
	if err != nil {
		return nil, fmt.Errorf("%w: %w", ErrInvalidShare, err)
	}

	h := sha512.New()
	h.Write(lvCat([]byte(dsiISK), e.sid, k))
	h.Write(transcript)
	return h.Sum(nil), nil
}

// scalarMult is X25519. It fails if the point has the wrong length or if the
// result is the neutral element, which happens for every low-order point.
func scalarMult(scalar *ecdh.PrivateKey, point []byte) ([]byte, error) {
	pub, err := ecdh.X25519().NewPublicKey(point)
	if err != nil {
		return nil, err
	}
	return scalar.ECDH(pub)
}

// generator derives the secret generator of the exchange from the password.
func generator(prs, ci, sid []byte) ([]byte, error) {
	sum := sha512.Sum512(generatorString(prs, ci, sid))
	// SetBytes ignores the top bit, as decodeUCoordinate in RFC 7748 does.
	r, err := new(field.Element).SetBytes(sum[:shareSize])
	if err != nil {
		return nil, fmt.Errorf("cpace: decoding field element: %w", err)
	}
	return elligator2(r).Bytes(), nil
}

// elligator2 maps a field element to the u-coordinate of a point on Curve25519,
// following RFC 9380 with the non-square Z = 2.
func elligator2(r *field.Element) *field.Element {
	one := new(field.Element).One()
	a := new(field.Element).Mult32(one, curveA)

	// v = -A / (1 + 2r^2). The denominator is never zero because 2 is not a square.
	d := new(field.Element).Square(r)
	d.Add(d, d)
	d.Add(d, one)
	v := new(field.Element).Invert(d)
	v.Multiply(v, a)
	v.Negate(v)

	// gx = v^3 + A*v^2 + v
	v2 := new(field.Element).Square(v)
	gx := new(field.Element).Multiply(v2, v)
	gx.Add(gx, new(field.Element).Multiply(a, v2))
	gx.Add(gx, v)

	_, isSquare := new(field.Element).SqrtRatio(gx, one)

	// The result is v if gx is a square, and -v - A otherwise.
	alt := new(field.Element).Add(v, a)
	alt.Negate(alt)
	return new(field.Element).Select(v, alt, isSquare)
}

// generatorString builds the hash input for the generator. The zero padding makes
// the password fill the first hash block on its own.
func generatorString(prs, ci, sid []byte) []byte {
	pad := max(0, sha512.BlockSize-1-len(prependLen(prs))-len(prependLen([]byte(dsi))))
	return lvCat([]byte(dsi), prs, make([]byte, pad), ci, sid)
}

// prependLen returns data preceded by its length in LEB128 encoding.
func prependLen(data []byte) []byte {
	out := binary.AppendUvarint(make([]byte, 0, len(data)+2), uint64(len(data)))
	return append(out, data...)
}

// lvCat concatenates the parts, each preceded by its length.
func lvCat(parts ...[]byte) []byte {
	var out []byte
	for _, p := range parts {
		out = append(out, prependLen(p)...)
	}
	return out
}
