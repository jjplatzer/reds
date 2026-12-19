//go:build libtiff

package main

/*
#cgo pkg-config: libtiff-4
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <tiffio.h>

static TIFF* openDEM(const char* path) {
  TIFFOpenOptions* opts = TIFFOpenOptionsAlloc();
  if (!opts) return NULL;
  TIFFOpenOptionsSetMaxSingleMemAlloc(opts, 16 * 1024 * 1024);
  TIFF* f = TIFFOpenExt(path, "rm", opts);
  TIFFOpenOptionsFree(opts);
  return f;
}

// The USGS current product uses tiled Float32 PixelIsArea rasters.
// libtiff exposes unregistered GeoTIFF tags as counted fields.
static int counted(TIFF* f, uint32_t tag, TIFFDataType type) {
  const TIFFField* field = TIFFFindField(f, tag, type);
  return field && TIFFFieldPassCount(field) &&
         TIFFFieldReadCount(field) == TIFF_VARIABLE2;
}

static int checkDEM(TIFF* f, int north, int west, unsigned* size,
                    unsigned* pad) {
  uint32_t w, h, tw, th, n;
  uint16_t bits, format, samples, *keys;
  double *scale, *tie;
  char* nodata;
  if (!TIFFGetField(f, TIFFTAG_IMAGEWIDTH, &w) ||
      !TIFFGetField(f, TIFFTAG_IMAGELENGTH, &h) || w != h || w < 3600 ||
      w > 3612 || w % 2 != 0 || !counted(f, 33550, TIFF_DOUBLE) ||
      !counted(f, 33922, TIFF_DOUBLE) || !counted(f, 34735, TIFF_SHORT) ||
      !counted(f, 42113, TIFF_ASCII) ||
      !TIFFGetField(f, TIFFTAG_TILEWIDTH, &tw) ||
      !TIFFGetField(f, TIFFTAG_TILELENGTH, &th) || tw != th || tw < 64 ||
      tw > 1024 || !TIFFGetField(f, TIFFTAG_BITSPERSAMPLE, &bits) ||
      bits != 32 || !TIFFGetField(f, TIFFTAG_SAMPLEFORMAT, &format) ||
      format != SAMPLEFORMAT_IEEEFP ||
      !TIFFGetField(f, TIFFTAG_SAMPLESPERPIXEL, &samples) || samples != 1 ||
      !TIFFGetField(f, 33550, &n, &scale) || n != 3 ||
      !(fabs(scale[0] * 3600 - 1) < 1e-7 && fabs(scale[1] * 3600 - 1) < 1e-7) ||
      !TIFFGetField(f, 33922, &n, &tie) || n != 6 || tie[0] != 0 ||
      tie[1] != 0 ||
      !(fabs(tie[3] - west + (w - 3600) / 7200.) < 1e-8 &&
        fabs(tie[4] - north - (w - 3600) / 7200.) < 1e-8) ||
      !TIFFGetField(f, 42113, &n, &nodata) || n != 8 ||
      memcmp(nodata, "-999999", 8) || !TIFFGetField(f, 34735, &n, &keys) ||
      n < 4 || n < 4 + 4 * keys[3])
    return 0;
  int area = 0, nad = 0;
  for (unsigned i = 4; i < 4 + 4 * keys[3]; i += 4) {
    if (keys[i + 1] || keys[i + 2] != 1) continue;
    if (keys[i] == 1025) area = keys[i + 3] == 1;
    if (keys[i] == 2048) nad = keys[i + 3] == 4269;
  }
  *size = tw;
  *pad = (w - 3600) / 2;
  return area && nad && TIFFTileSize(f) == tw * tw * 4;
}
*/
import "C"

import (
	"fmt"
	"math"
	"unsafe"
)

func readDEM(path string, t tile) ([]int16, error) {
	p := C.CString(path)
	defer C.free(unsafe.Pointer(p))
	f := C.openDEM(p)
	if f == nil {
		return nil, fmt.Errorf("cannot open %s", path)
	}
	defer C.TIFFClose(f)
	var width, border C.uint
	if C.checkDEM(f, C.int(t.north), C.int(t.west), &width, &border) == 0 {
		return nil, fmt.Errorf("%s: unexpected USGS raster format or georeferencing", path)
	}
	size := int(width)
	buf := make([]float32, size*size)
	dst := make([]int16, degree*degree)
	pad := int(border)
	for y := 0; y < degree+pad; y += size {
		for x := 0; x < degree+pad; x += size {
			if int(C.TIFFReadTile(f, unsafe.Pointer(&buf[0]), C.uint32_t(x), C.uint32_t(y), 0, 0)) != len(buf)*4 {
				return nil, fmt.Errorf("bad TIFF block at %d,%d", x, y)
			}
			for j := max(pad, y); j < min(y+size, degree+pad); j++ {
				for i := max(pad, x); i < min(x+size, degree+pad); i++ {
					m := float64(buf[(j-y)*size+i-x])
					var h int16 = missing
					// Some USGS rasters (e.g. n42w079) also contain untagged NaNs.
					if m != -999999 && !math.IsNaN(m) {
						ft := math.Round(m / .3048)
						if !(ft > missing && ft <= 32767) {
							return nil, fmt.Errorf("invalid elevation %g", m)
						}
						h = int16(ft)
					}
					dst[(j-pad)*degree+i-pad] = h
				}
			}
		}
	}
	return dst, nil
}
