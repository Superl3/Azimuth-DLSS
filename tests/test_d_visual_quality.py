"""CPU reference for D experiments. No GPU/image-quality claim.
The original preflight math is reused; this regression has no NumPy dependency.
"""
import math
import random
import struct
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SEED = 20261205

def estimate(b, c):
    if not any(abs(x-y) > t for x, y, t in zip(b, c, (.00048, .00048, .00048, .16))):
        return (0.,)*4
    delta = [c[i]-b[i] for i in range(3)]
    alpha = min(1., max(0., *(max(d/max(1-b[i], 1/1023), -d/max(b[i], 1/1023))
                              for i, d in enumerate(delta))))
    return tuple(max(0., min(alpha, c[i]-(1-alpha)*b[i])) for i in range(3))+(alpha,)

def mix(a, b, t):
    return a+(b-a)*t

def bilerp(q, t, u):
    return tuple(mix(mix(q[0][i], q[1][i], t), mix(q[2][i], q[3][i], t), u)
                 for i in range(4))

def clamp(v):
    return min(1., max(0., v))

def merge(e, post, sr, t, u, fast=False):
    rgb = tuple(clamp(e[i]+(1-e[3])*sr[i]) for i in range(3))
    if fast and not e[3] > 0:
        return rgb+(sr[3],)
    return rgb+(bilerp(post, t, u)[3] if e[3] > 0 else sr[3],)

def half(v):
    return struct.unpack("<e", struct.pack("<e", v))[0]

def axis_weights(src, dst, pixel):
    """Integer numerators in destination-pixel units, as in HLSL."""
    lo, hi = pixel*src, (pixel+1)*src
    first, last = lo//dst, (hi+dst-1)//dst
    return [(i, min(hi, (i+1)*dst)-max(lo, i*dst)) for i in range(first, last)]

class VisualQuality(unittest.TestCase):
    def test_hud_alpha_ambiguity(self):
        b, c, sr = .4, .5, .8
        amin = (c-b)/(1-b)
        self.assertAlmostEqual(c+(1-amin)*(sr-b), 5/6)
        self.assertAlmostEqual(c+(1-.5)*(sr-b), .7)
        self.assertAlmostEqual(c+(1-1.)*(sr-b), .5)

    def test_hud_fast_and_fp16_precision(self):
        rng = random.Random(SEED)
        def pixel():
            return tuple(rng.randrange(1024)/1023 for _ in range(3))+(rng.randrange(4)/3,)
        zero = 0
        max_error = 0.
        for k in range(24000):
            b = [pixel() for _ in range(4)]
            c = [pixel() for _ in range(4)]
            if k%4 == 0:
                c = b[:]
            elif k%4 == 1:
                c = [x[:3]+(y[3],) for x, y in zip(b, c)]
            elif k%4 == 2:
                c = b[:3]+c[3:]
            sr = pixel()
            t, u = (0., 1.) if k%7 == 0 else (rng.random(), rng.random())
            taps = [estimate(x, y) for x, y in zip(b, c)]
            e = bilerp(taps, t, u)
            eh = bilerp([tuple(half(v) for v in x) for x in taps], t, u)
            ref = merge(e, c, sr, t, u)
            self.assertEqual(ref, merge(e, c, sr, t, u, True))
            if not e[3] > 0:
                zero += 1
            actual = merge(eh, c, sr, t, u, True)
            self.assertEqual(actual[3], ref[3])
            # Each channel and opacity rounded to binary16: abs error <= 2^-12
            # for [0,1]. Convex interpolation and saturation are nonexpansive.
            for x, y in zip(actual[:3], ref[:3]):
                max_error = max(max_error, abs(x-y))
                self.assertLessEqual(abs(x-y), 2**-11 + 1e-12)
                self.assertLessEqual(abs(round(x*1023)-round(y*1023)), 1)
        self.assertGreaterEqual(zero, 12000)
        print(f"HUD: 24000 footprints, {zero} zero-alpha, max FP16 model error {max_error:.9g}")

    def test_integer_footprint(self):
        for src, dst in [(3840,2592),(1600,1080),(1920,1280),(1080,720),
                         (1920,640),(1080,360),(1001,334),(8,5),(7,7)]:
            coverage = [0]*src
            for p in range(dst):
                q = axis_weights(src,dst,p)
                self.assertLessEqual(len(q),4)
                self.assertEqual(sum(w for _,w in q),src)
                for i, w in q:
                    self.assertTrue(0 <= i < src and 0 < w <= dst)
                    coverage[i] += w
            self.assertEqual(coverage,[dst]*src)
        # Fractional coverage avoids the point-sample loss of an edge impulse.
        self.assertEqual(axis_weights(8,5,1),[(1,2),(2,5),(3,1)])
        # 3x checkerboard: area weights preserve global mean; bilinear at
        # integer centres may alias an impulse pattern entirely.
        for py in range(2):
            for px in range(2):
                v = sum(((x+y)&1)*wx*wy
                        for x,wx in axis_weights(6,2,px)
                        for y,wy in axis_weights(6,2,py))/36
                self.assertIn(v,(4/9,5/9))

    def test_source_wiring(self):
        boot = (ROOT/"src/owned_play_bootstrap.inl").read_text()
        ini = (ROOT/"release/azimuth_owned_play.ini").read_text()
        for key, env in (("HUDDeltaFastPath","FH2_HUD_DELTA_FAST_PATH"),
                         ("HUDPrecomputeFP16","FH2_HUD_PRECOMPUTE_FP16"),
                         ("PostFXAreaDownsample","FH2_POSTFX_AREA_DOWNSAMPLE"),
                         ("ShaderDisasm","AZIMUTH_DEBUG_SHADER_DISASM"),
                         ("MotionBlurExactOff","FH2_POSTFX_BLUR_EXACT_OFF")):
            self.assertIn(key+"=0",ini)
            self.assertIn('L"'+key+'",0,ini',boot)
            self.assertIn('L"'+env+'"',boot)
        vis = (ROOT/"src/visible_sr.inl").read_text()
        hdr = (ROOT/"src/hdr_replay.inl").read_text()
        self.assertIn("desc.RTVFormats[0]=azvis_hud_overlay_format",vis)
        self.assertIn("d.Format=azvis_hud_overlay_format",vis)
        self.assertIn("view.Format=azvis_hud_overlay_format",hdr)
        self.assertIn("D3D12_FORMAT_SUPPORT1_SHADER_LOAD",vis)
        shader = (ROOT/"src/visible_merge_shader.h").read_text()
        self.assertIn("AZVIS_HUD_FAST_PATH && AZVIS_HUD_PRECOMPUTE_READ",shader)
        self.assertIn("[branch] if(!(e.a>0))",shader)
        self.assertIn("return sum/float(w*h)",(ROOT/"src/postfx_downsample_shader.h").read_text())

if __name__ == "__main__":
    unittest.main()
