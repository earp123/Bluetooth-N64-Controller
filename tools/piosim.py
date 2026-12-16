"""Cycle-level simulator for the subset of RP2040 PIO used by joybus.pio.

Reads the assembled instruction list from the generated joybus.pio.h and checks
TX waveform timing, RX decoding (incl. the terminator / exact bit count), the
merged sniffer-frame case and the host->device turnaround. Run it after any
edit to joybus.pio:

    python3 tools/piosim.py build/lib/joybus/joybus.pio.h
"""
import re, sys

SRC = open(sys.argv[1]).read()
PROG = [int(m, 16) for m in re.findall(r'0x([0-9a-f]{4}), //', SRC)]
WRAP_TARGET, WRAP = 0, len(PROG) - 1
SYNC = 2          # input synchroniser depth (cycles)
THRESH = 8

class SM:
    def __init__(self):
        self.x = 0xFFFFFFFF; self.y = 0; self.osr = 0; self.isr = 0
        self.osr_cnt = 32; self.isr_cnt = 0; self.pc = 0; self.delay = 0
        self.txf = []; self.rxf = []; self.irq = set()
        self.pindir = 0            # 1 = driving low
        self.line_hist = [1] * (SYNC + 1)
        self.cycle = 0
        self.ext_low = lambda t: False
        self.events = []           # (cycle, 'drive'/'release')
        self.stalled = False

    def line_now(self):
        return 0 if (self.pindir or self.ext_low(self.cycle)) else 1
    def pin(self):                 # what the SM sees (synchronised)
        return self.line_hist[0]

    def opportunistic_pull(self):
        if self.osr_cnt >= THRESH and self.txf:
            self.osr = self.txf.pop(0); self.osr_cnt = 0

    def step(self):
        # advance synchroniser with the real line level of this cycle
        self.line_hist = self.line_hist[1:] + [self.line_now()]
        if self.delay:
            self.delay -= 1; self.cycle += 1; return
        ins = PROG[self.pc]; op = ins >> 13; dly = (ins >> 8) & 0x1F
        stall = False; next_pc = self.pc + 1
        if op == 0:   # JMP
            cond = (ins >> 5) & 7; addr = ins & 0x1F; take = False
            if cond == 0: take = True
            elif cond == 1: take = self.x == 0
            elif cond == 2: take = self.x != 0; self.x = (self.x - 1) & 0xFFFFFFFF
            elif cond == 3: take = self.y == 0
            elif cond == 4: take = self.y != 0; self.y = (self.y - 1) & 0xFFFFFFFF
            elif cond == 5: take = self.x != self.y
            elif cond == 6: take = self.pin() == 1
            elif cond == 7: take = self.osr_cnt < THRESH
            if take: next_pc = addr
        elif op == 1: # WAIT
            pol = (ins >> 7) & 1; src = (ins >> 5) & 3
            assert src == 1  # PIN (IN-mapped)
            if self.pin() != pol: stall = True
        elif op == 2: # IN
            src = (ins >> 5) & 7; n = ins & 0x1F or 32
            val = {0: self.pin(), 1: self.x, 2: self.y, 3: 0, 6: self.isr, 7: self.osr}[src] & ((1 << n) - 1)
            self.isr = ((self.isr << n) | val) & 0xFFFFFFFF; self.isr_cnt += n
            if self.isr_cnt >= THRESH:
                self.rxf.append(self.isr); self.isr = 0; self.isr_cnt = 0
        elif op == 3: # OUT
            dst = (ins >> 5) & 7; n = ins & 0x1F or 32
            if self.osr_cnt >= THRESH:
                if not self.txf: stall = True
                else: self.osr = self.txf.pop(0); self.osr_cnt = 0
            if not stall:
                val = (self.osr >> (32 - n)) & ((1 << n) - 1)   # shift left
                self.osr = (self.osr << n) & 0xFFFFFFFF; self.osr_cnt += n
                if dst == 1: self.x = val
                elif dst == 2: self.y = val
                elif dst == 4:
                    newdir = val & 1
                    if newdir != self.pindir: self.events.append((self.cycle, 'drive' if newdir else 'release'))
                    self.pindir = newdir
                else: raise Exception('out dst %d' % dst)
                self.opportunistic_pull()
        elif op == 4: # PUSH/PULL
            if ins & 0x80:  # PULL
                ifempty = (ins >> 6) & 1; block = (ins >> 5) & 1
                if ifempty and self.osr_cnt < THRESH: pass
                elif self.txf: self.osr = self.txf.pop(0); self.osr_cnt = 0
                elif block: stall = True
                else: self.osr = self.x; self.osr_cnt = 0
            else: raise Exception('push')
        elif op == 5: # MOV
            dst = (ins >> 5) & 7; opx = (ins >> 3) & 3; src = ins & 7
            val = {0: self.pin(), 1: self.x, 2: self.y, 3: 0, 5: 0, 6: self.isr, 7: self.osr}[src]
            if opx == 1: val = (~val) & 0xFFFFFFFF
            if dst == 1: self.x = val
            elif dst == 2: self.y = val
            elif dst == 6: self.isr = val; self.isr_cnt = 0
            elif dst == 7: self.osr = val; self.osr_cnt = 0
            else: raise Exception('mov dst')
        elif op == 6: # IRQ
            rel = (ins >> 4) & 1; n = ins & 7
            self.irq.add(n)   # rel with sm 0
        elif op == 7: # SET
            dst = (ins >> 5) & 7; val = ins & 0x1F
            if dst == 1: self.x = val
            elif dst == 2: self.y = val
            elif dst == 4:
                newdir = val & 1
                if newdir != self.pindir: self.events.append((self.cycle, 'drive' if newdir else 'release'))
                self.pindir = newdir
            else: raise Exception('set dst')
        if stall:
            self.stalled = True; self.cycle += 1; return
        self.stalled = False
        self.pc = WRAP_TARGET if (next_pc == WRAP + 1 or (self.pc == WRAP and next_pc == self.pc + 1)) else next_pc
        self.delay = dly
        self.cycle += 1

    def run(self, n):
        for _ in range(n): self.step()

def frame_words(bytes_, stop_loops):
    return [((8 * len(bytes_) - 1) << 16)] + [((~b) & 0xFF) << 24 for b in bytes_] + [stop_loops << 24]

def decode_rx(words):
    data = [w & 0xFF for w in words]
    t = data[-1]; p = (t & -t).bit_length() - 1 if t else 7
    k = 7 - p; data[-1] = t & ~((2 << p) - 1) & 0xFF
    nbits = 8 * (len(data) - 1) + k
    bits = ''.join(format(b, '08b') for b in data)[:nbits]
    return nbits, bits

# ---------------------------------------------------------------- TX test
def test_tx(payload, stop_loops, label):
    sm = SM(); sm.run(20)                               # settle in idle
    sm.txf += frame_words(payload, stop_loops)
    sm.run(8 * len(payload) * 32 + 200)
    ev = sm.events
    expect_bits = ''.join(format(b, '08b') for b in payload)
    # pair up drive/release
    assert ev[0][1] == 'drive'
    lows = []; i = 0
    while i + 1 < len(ev):
        assert ev[i][1] == 'drive' and ev[i+1][1] == 'release'
        lows.append((ev[i][0], ev[i+1][0] - ev[i][0])); i += 2
    assert len(lows) == len(expect_bits) + 1, (len(lows), len(expect_bits))
    for n, (bit, (t0, low)) in enumerate(zip(expect_bits, lows)):
        want = 8 if bit == '1' else 24
        assert low == want, f'{label}: bit {n} ({bit}) low={low} want {want}'
        if n: assert t0 - lows[n-1][0] == 32, f'{label}: bit {n} period {t0 - lows[n-1][0]}'
    t0, low = lows[-1]
    assert t0 - lows[-2][0] == 32, f'{label}: stop bit period {t0 - lows[-2][0]}'
    assert low == 2 + stop_loops, f'{label}: stop low {low} want {2 + stop_loops}'
    assert sm.pc in (0, 1, 2, 15) and sm.x == 0xFFFFFFFF, f'{label}: not back in idle (pc={sm.pc}, x={sm.x:x})'
    assert not sm.txf and not sm.stalled
    print(f'TX ok: {label}: {len(payload)} bytes, stop low {low} cycles, {len(lows)} pulses')

test_tx([0x01], 6, 'host poll')
test_tx([0x05, 0x00, 0x02], 14, 'device identity')
test_tx([0xA5, 0x00, 0xFF, 0x7F], 14, 'device poll reply')
test_tx(list(range(33)), 14, '33-byte pak read reply')

# ---------------------------------------------------------------- RX test
def waveform(frames, start=50, gap_between=None):
    """frames: list of (bits_str, stop_low_cycles, delay_after_cycles)."""
    lows = []; t = start
    for bits, stop_low, delay_after in frames:
        for b in bits:
            lows.append((t, 8 if b == '1' else 24)); t += 32
        lows.append((t, stop_low)); t += stop_low + delay_after
    def ext_low(cyc):
        return any(t0 <= cyc < t0 + d for t0, d in lows)
    return ext_low, t

def test_rx(frames, label, expect_bits):
    sm = SM(); sm.ext_low, end = waveform(frames); sm.run(end + 200)
    assert 0 in sm.irq, f'{label}: no IRQ'
    nbits, bits = decode_rx(sm.rxf)
    assert bits == expect_bits, f'{label}: got {nbits} bits {bits}\n want {len(expect_bits)} {expect_bits}'
    assert sm.pc in (0, 1, 2, 15) and sm.x == 0xFFFFFFFF, f'{label}: not idle after frame'
    print(f'RX ok: {label}: {nbits} bits, {len(sm.rxf)} words, terminator 0x{sm.rxf[-1] & 0xFF:02x}')

# lone console command 0x01 + 1us stop
test_rx([('00000001', 8, 500)], 'console poll cmd', '00000001' + '1')
# lone controller reply, 2us stop
reply = '10100101' + '00000000' + '11111111' + '01111111'
test_rx([(reply, 16, 500)], 'controller reply', reply + '1')
# sniffer: command, 1us stop, controller answers 2.5us later -> one merged frame
test_rx([('00000001', 8, 20), (reply, 16, 500)], 'merged cmd+reply', '00000001' + '1' + reply + '1')
# sniffer: controller answers slowly (6 us) -> two frames; check the first one only
sm = SM(); sm.ext_low, end = waveform([('00000001', 8, 48), (reply, 16, 500)]); sm.run(end + 200)
nb, bits = decode_rx(sm.rxf[:2]); assert bits == '000000011', bits
print('RX ok: slow reply splits into two frames (first = 9 bits)')
# all-zero and all-one bytes (worst case for sampling)
test_rx([('00000000' + '11111111' + '00000000', 16, 500)], 'zeros/ones', '00000000' + '11111111' + '00000000' + '1')

# ---------------------------------------------------------------- full transaction: host sends, device replies 2.5us later
sm = SM(); sm.run(20)
sm.txf += frame_words([0x01], 6)
# device reply starts 20 cycles after our stop bit release
rep_start = [None]
orig_events = sm.events
def ext(cyc):
    if rep_start[0] is None:
        rel = [c for c, e in sm.events if e == 'release']
        if len(rel) == 9: rep_start[0] = rel[-1] + 20
        return False
    t = rep_start[0]
    for i, b in enumerate(reply):
        t0 = t + 32 * i
        if t0 <= cyc < t0 + (8 if b == '1' else 24): return True
    t0 = t + 32 * len(reply)
    return t0 <= cyc < t0 + 16
sm.ext_low = ext; sm.run(32 * 9 + 32 * 33 + 400)
nbits, bits = decode_rx(sm.rxf)
assert bits == reply + '1', bits
assert 0 in sm.irq
print(f'TX->RX turnaround ok: host poll then reply decoded ({nbits} bits)')

# slow pull-up: line stays low 12 cycles after our stop-bit release, then reply 20 cycles later
sm = SM(); sm.run(20); sm.txf += frame_words([0x01], 6)
rep_start = [None]
def ext2(cyc):
    rel = [c for c, e in sm.events if e == 'release']
    if len(rel) == 9:
        if cyc < rel[-1] + 12: return True          # slow rise
        if rep_start[0] is None: rep_start[0] = rel[-1] + 12 + 20
    if rep_start[0] is None: return False
    t = rep_start[0]
    for i, b in enumerate(reply):
        t0 = t + 32 * i
        if t0 <= cyc < t0 + (8 if b == '1' else 24): return True
    t0 = t + 32 * len(reply)
    return t0 <= cyc < t0 + 16
sm.ext_low = ext2; sm.run(32 * 9 + 32 * 33 + 400)
nbits, bits = decode_rx(sm.rxf)
assert bits == reply + '1', (nbits, bits)
print('slow pull-up after stop bit: no spurious frame, reply decoded')
print('ALL OK')
