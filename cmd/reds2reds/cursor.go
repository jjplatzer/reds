package main

// X11 cursor.bdf left_ptr (8×14) and left_ptr_mask (10×16). Both origins
// are the tip; the foreground begins one pixel inside the mask on each axis.
func dcbCursor() *cursorBitmap {
	foreground := [...]byte{0x80, 0xc0, 0xe0, 0xf0, 0xf8, 0xfc, 0xfe, 0xff, 0xf8, 0xd8, 0x8c, 0x0c, 0x06, 0x06}
	mask := [...]uint16{0xc003, 0xe000, 0xf000, 0xf800, 0xfc00, 0xfe00, 0xff00, 0xff80, 0xffc0, 0xffc0, 0xfe00, 0xef00, 0xcf00, 0x0780, 0x0780, 0x0300}
	const width = 10
	c := &cursorBitmap{Name: "left_ptr", Width: width, Height: len(mask), Hotspot: [2]int{1, 1}, Pixels: make([]uint32, width*len(mask))}
	for y, row := range mask {
		for x := 0; x < width; x++ {
			if row&(0x8000>>x) == 0 {
				continue
			}
			color := uint32(0x000000ff)
			if x >= 1 && x <= 8 && y >= 1 && y <= len(foreground) && foreground[y-1]&(0x80>>(x-1)) != 0 {
				color = 0xffffffff
			}
			c.Pixels[y*width+x] = color
		}
	}
	return c
}
