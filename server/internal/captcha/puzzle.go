package captcha

import (
	"bytes"
	"crypto/rand"
	"encoding/base64"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"math/big"
)

const (
	// Width is the rendered background PNG width in pixels.
	Width = 300
	// Height is the rendered background PNG height in pixels.
	Height = 150
	// PieceSize is the square cutout piece PNG edge length in pixels.
	PieceSize = 48

	minTargetX = 92
	maxTargetX = Width - PieceSize - 16
	minTargetY = 16
	maxTargetY = Height - PieceSize - 16

	bodyX = 2
	bodyY = 8
	bodyW = 38
	bodyH = 38
	tabR  = 7
)

type generatedPuzzle struct {
	targetX  int
	targetY  int
	bgPNG    string
	piecePNG string
}

type rgbPalette struct {
	gradA  [3]uint8
	gradB  [3]uint8
	accent [3]uint8
	shapeA [3]uint8
	shapeB [3]uint8
}

var themes = []rgbPalette{
	{
		gradA:  [3]uint8{22, 34, 44},
		gradB:  [3]uint8{34, 68, 72},
		accent: [3]uint8{28, 178, 160},
		shapeA: [3]uint8{48, 96, 104},
		shapeB: [3]uint8{18, 118, 112},
	},
	{
		gradA:  [3]uint8{28, 30, 46},
		gradB:  [3]uint8{52, 62, 86},
		accent: [3]uint8{45, 190, 175},
		shapeA: [3]uint8{76, 86, 116},
		shapeB: [3]uint8{38, 134, 128},
	},
	{
		gradA:  [3]uint8{230, 238, 240},
		gradB:  [3]uint8{192, 214, 216},
		accent: [3]uint8{14, 122, 114},
		shapeA: [3]uint8{156, 186, 192},
		shapeB: [3]uint8{118, 158, 160},
	},
	{
		gradA:  [3]uint8{32, 40, 38},
		gradB:  [3]uint8{56, 78, 72},
		accent: [3]uint8{72, 196, 158},
		shapeA: [3]uint8{84, 108, 100},
		shapeB: [3]uint8{44, 128, 108},
	},
}

func randInt(minVal, maxVal int) (int, error) {
	span := maxVal - minVal + 1
	n, err := rand.Int(rand.Reader, big.NewInt(int64(span)))
	if err != nil {
		return 0, fmt.Errorf("captcha: random: %w", err)
	}
	return minVal + int(n.Int64()), nil
}

// buildPalette creates a fixed 64-color palette:
//   - index 0: transparent (for piece PNG)
//   - index 1..48: 48 quantized matte scene colors
//   - index 49: cutout shadow fill
//   - index 50: cutout bright stroke / piece highlight
//   - index 51: decoy subtle contour
//   - index 52..63: accent/band shades
func buildPalette(t rgbPalette) color.Palette {
	p := make(color.Palette, 64)
	p[0] = color.RGBA{0, 0, 0, 0}
	for i := range 32 {
		f := float64(i) / 31.0
		p[1+i] = lerpColor(t.gradA, t.gradB, f)
	}
	for i := range 16 {
		f := float64(i) / 15.0
		p[33+i] = lerpColor(t.shapeA, t.shapeB, f)
	}
	p[49] = color.RGBA{10, 14, 18, 255}
	p[50] = color.RGBA{240, 248, 246, 255}
	p[51] = lerpColor(t.gradA, t.accent, 0.25)
	for i := range 12 {
		f := float64(i) / 11.0
		p[52+i] = lerpColor(t.shapeB, t.accent, f)
	}
	return p
}

func lerpColor(a, b [3]uint8, f float64) color.RGBA {
	clamp := func(v float64) uint8 {
		if v < 0 {
			return 0
		}
		if v > 255 {
			return 255
		}
		return uint8(v + 0.5)
	}
	return color.RGBA{
		R: clamp(float64(a[0])*(1-f) + float64(b[0])*f),
		G: clamp(float64(a[1])*(1-f) + float64(b[1])*f),
		B: clamp(float64(a[2])*(1-f) + float64(b[2])*f),
		A: 255,
	}
}

func insideRoundedRect(px, py, x0, y0, w, h, r int) bool {
	if px < x0 || px >= x0+w || py < y0 || py >= y0+h {
		return false
	}
	dx := 0
	if px < x0+r {
		dx = (x0 + r) - px
	} else if px >= x0+w-r {
		dx = px - (x0 + w - r - 1)
	}
	dy := 0
	if py < y0+r {
		dy = (y0 + r) - py
	} else if py >= y0+h-r {
		dy = py - (y0 + h - r - 1)
	}
	return dx*dx+dy*dy <= r*r
}

func insideCircle(px, py, cx, cy, r int) bool {
	dx := px - cx
	dy := py - cy
	return dx*dx+dy*dy <= r*r
}

// buildMask returns a 48x48 boolean jigsaw mask and its 1px border mask.
func buildMask() ([PieceSize][PieceSize]bool, [PieceSize][PieceSize]bool) {
	var mask [PieceSize][PieceSize]bool
	topCX, topCY := bodyX+bodyW/2, bodyY
	rightCX, rightCY := bodyX+bodyW, bodyY+bodyH/2
	for y := range PieceSize {
		for x := range PieceSize {
			mask[y][x] = insideRoundedRect(x, y, bodyX, bodyY, bodyW, bodyH, 5) ||
				insideCircle(x, y, topCX, topCY, tabR) ||
				insideCircle(x, y, rightCX, rightCY, tabR)
		}
	}
	var edge [PieceSize][PieceSize]bool
	for y := range PieceSize {
		for x := range PieceSize {
			if !mask[y][x] {
				continue
			}
			for dy := -1; dy <= 1; dy++ {
				for dx := -1; dx <= 1; dx++ {
					if dx == 0 && dy == 0 {
						continue
					}
					nx, ny := x+dx, y+dy
					if nx < 0 || nx >= PieceSize || ny < 0 || ny >= PieceSize || !mask[ny][nx] {
						edge[y][x] = true
					}
				}
			}
		}
	}
	return mask, edge
}

var (
	puzzleMask, puzzleEdge = buildMask()
)

func generatePuzzle() (generatedPuzzle, error) {
	targetX, err := randInt(minTargetX, maxTargetX)
	if err != nil {
		return generatedPuzzle{}, err
	}
	targetY, err := randInt(minTargetY, maxTargetY)
	if err != nil {
		return generatedPuzzle{}, err
	}
	themeIdx, err := randInt(0, len(themes)-1)
	if err != nil {
		return generatedPuzzle{}, err
	}
	// Generate decorative shapes using crypto/rand.
	type circleShape struct {
		cx, cy, r int
		accent    bool
	}
	circles := make([]circleShape, 5)
	for i := range circles {
		cx, err := randInt(16, Width-16)
		if err != nil {
			return generatedPuzzle{}, err
		}
		cy, err := randInt(12, Height-12)
		if err != nil {
			return generatedPuzzle{}, err
		}
		r, err := randInt(16, 44)
		if err != nil {
			return generatedPuzzle{}, err
		}
		circles[i] = circleShape{cx: cx, cy: cy, r: r, accent: i%2 == 0}
	}
	slope, err := randInt(2, 6)
	if err != nil {
		return generatedPuzzle{}, err
	}
	barOffset, err := randInt(0, 60)
	if err != nil {
		return generatedPuzzle{}, err
	}
	// Subtle decoy cutout position far from targetX so edge-detection bots are misled.
	decoyX := targetX - 70
	if decoyX < 18 {
		decoyX = targetX + 70
	}
	if decoyX+PieceSize > Width-10 {
		decoyX = 24
	}
	decoyY, err := randInt(minTargetY, maxTargetY)
	if err != nil {
		return generatedPuzzle{}, err
	}

	pal := buildPalette(themes[themeIdx])
	bg := image.NewPaletted(image.Rect(0, 0, Width, Height), pal)
	piece := image.NewPaletted(image.Rect(0, 0, PieceSize, PieceSize), pal)

	for y := range Height {
		for x := range Width {
			g := ((x*2 + y*3) * 31) / (Width*2 + Height*3)
			if g > 31 {
				g = 31
			}
			idx := uint8(1 + g)
			// Diagonal matte stripe pattern.
			stripe := (x + y*slope/3 + barOffset) % 52
			if stripe < 12 {
				idx = uint8(33 + (stripe * 15 / 11))
			}
			// Geometric overlapping circles.
			for i, c := range circles {
				if insideCircle(x, y, c.cx, c.cy, c.r) {
					if c.accent {
						idx = uint8(52 + ((x + y + i*3) % 12))
					} else {
						idx = uint8(33 + ((x/4 + y/4 + i*5) % 16))
					}
				}
			}
			// Fine grid dots for visual alignment cues.
			if x%18 == 0 && y%18 == 0 {
				idx = 51
			}
			bg.SetColorIndex(x, y, idx)
		}
	}

	// Copy piece pixels from clean artwork before stamping cutout onto background.
	for py := range PieceSize {
		for px := range PieceSize {
			if !puzzleMask[py][px] {
				piece.SetColorIndex(px, py, 0)
				continue
			}
			if puzzleEdge[py][px] {
				piece.SetColorIndex(px, py, 50)
			} else {
				piece.SetColorIndex(px, py, bg.ColorIndexAt(targetX+px, targetY+py))
			}
		}
	}

	// Subtle decoy outline on background.
	for py := range PieceSize {
		for px := range PieceSize {
			if puzzleEdge[py][px] {
				dx, dy := decoyX+px, decoyY+py
				if dx >= 0 && dx < Width && dy >= 0 && dy < Height {
					bg.SetColorIndex(dx, dy, 51)
				}
			}
		}
	}

	// Stamp target cutout shadow and highlight border onto background.
	for py := range PieceSize {
		for px := range PieceSize {
			if !puzzleMask[py][px] {
				continue
			}
			bx, by := targetX+px, targetY+py
			if puzzleEdge[py][px] {
				bg.SetColorIndex(bx, by, 50)
			} else {
				bg.SetColorIndex(bx, by, 49)
			}
		}
	}

	bgBytes, err := encodePNG(bg)
	if err != nil {
		return generatedPuzzle{}, err
	}
	pieceBytes, err := encodePNG(piece)
	if err != nil {
		return generatedPuzzle{}, err
	}
	return generatedPuzzle{
		targetX:  targetX,
		targetY:  targetY,
		bgPNG:    base64.StdEncoding.EncodeToString(bgBytes),
		piecePNG: base64.StdEncoding.EncodeToString(pieceBytes),
	}, nil
}

func encodePNG(img image.Image) ([]byte, error) {
	var buf bytes.Buffer
	enc := png.Encoder{CompressionLevel: png.BestCompression}
	if err := enc.Encode(&buf, img); err != nil {
		return nil, fmt.Errorf("captcha: encode png: %w", err)
	}
	return buf.Bytes(), nil
}
