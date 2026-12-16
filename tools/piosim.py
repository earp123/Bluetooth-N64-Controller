"""Cycle-level simulator for the subset of RP2040 PIO used by joybus.pio.

Reads the assembled program from the generated joybus.pio.h and checks, at
8 PIO cycles per microsecond:

  - TX bit / stop timing (host 1 us stop, device 2 us stop, multi-word frames)
  - device role: count-based RX of 1-, 3- and 35-byte commands, reply start
    time after the console's stop bit, CPU latency margin for the bit count
  - host role: command out, reply in, turnaround
  - aborts: runt pulses, truncated frames, unknown-length frames

Run after any edit to joybus.pio:

    python3 tools/piosim.py build/lib/joybus/joybus.pio.h
"""
import re, sys

SRC = open(sys.argv[1]).read()
PROG = [int(m, 16) for m in re.findall(r'0x([0-9a-f]{4}), //', SRC)]
def sym(name):
    return int(re.search(r'#define joybus_%s (\d+)' % name, SRC).group(1))
WRAP_TARGET, WRAP = sym('wrap_target'), sym('wrap')
OFF_IDLE = sym('offset_idle')
SYNC = 2          # input synchroniser depth (cycles)
PULL_THRESH, PUSH_THRESH = 32, 8
FIFO_DEPTH = 4
CYC_US = 8

assert len(PROG) <= 32, f'program is {len(PROG)} instructions'

class SM:
    def __init__(self):
        self.x = 0; self.y = 0; self.osr = 0; self.isr = 0
        self.osr_cnt = 32; self.isr_cnt = 0; self.pc = OFF_IDLE; self.delay = 0
        self.txf = []; self.rxf = []; self.irq = False
        self.pindir = 0            # 1 = driving low
        self.line_hist = [1] * (SYNC + 1)
        self.cycle = 0
        self.ext_low = lambda t: False
        self.events = []           # (cycle, 'drive'/'release')
        self.rx_log = []           # (cycle, word, irq_flag_at_push)
        self.stalled = False

    def line_now(self):
        return 0 if (self.pindir or self.ext_low(self.cycle)) else 1
    def pin(self):
        return self.line_hist[0]
    def setdir(self, d):
        if d != self.pindir: self.events.append((self.cycle, 'drive' if d else 'release'))
        self.pindir = d
    def push_word(self):
        if len(self.rxf) >= FIFO_DEPTH: return False
        self.rxf.append(self.isr); self.rx_log.append((self.cycle, self.isr, self.irq))
        self.isr = 0; self.isr_cnt = 0
        return True
    def idle(self):
        return OFF_IDLE <= self.pc < OFF_IDLE + 3

    def step(self):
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
            elif cond == 7: take = self.osr_cnt < PULL_THRESH
            if take: next_pc = addr
        elif op == 1: # WAIT
            pol = (ins >> 7) & 1; src = (ins >> 5) & 3
            assert src == 1
            if self.pin() != pol: stall = True
        elif op == 2: # IN
            src = (ins >> 5) & 7; n = ins & 0x1F or 32
            if self.isr_cnt >= PUSH_THRESH and not self.push_word(): stall = True
            else:
                val = {0: self.pin(), 1: self.x, 2: self.y, 3: 0}[src] & ((1 << n) - 1)
                self.isr = ((self.isr << n) | val) & 0xFFFFFFFF; self.isr_cnt += n
                if self.isr_cnt >= PUSH_THRESH: self.push_word()   # autopush (may stall next IN)
        elif op == 3: # OUT (autopull off)
            dst = (ins >> 5) & 7; n = ins & 0x1F or 32
            val = (self.osr >> (32 - n)) & ((1 << n) - 1) if n < 32 else self.osr
            self.osr = (self.osr << n) & 0xFFFFFFFF if n < 32 else 0
            self.osr_cnt = min(32, self.osr_cnt + n)
            if dst == 1: self.x = val
            elif dst == 2: self.y = val
            elif dst == 3: pass
            elif dst == 4: self.setdir(val & 1)
            else: raise Exception('out dst %d' % dst)
        elif op == 4: # PUSH/PULL
            if ins & 0x80:  # PULL
                ifempty = (ins >> 6) & 1; block = (ins >> 5) & 1
                if ifempty and self.osr_cnt < PULL_THRESH: pass
                elif self.txf: self.osr = self.txf.pop(0); self.osr_cnt = 0
                elif block: stall = True
                else: self.osr = self.x; self.osr_cnt = 0
            else:           # PUSH
                block = (ins >> 5) & 1
                if not self.push_word() and block: stall = True
        elif op == 5: # MOV
            dst = (ins >> 5) & 7; opx = (ins >> 3) & 3; src = ins & 7
            if src == 5: val = 0xFFFFFFFF if len(self.txf) < 1 else 0   # STATUS: TX level < 1
            else: val = {0: self.pin(), 1: self.x, 2: self.y, 3: 0, 6: self.isr, 7: self.osr}[src]
            if opx == 1: val = (~val) & 0xFFFFFFFF
            if dst == 1: self.x = val
            elif dst == 2: self.y = val
            else: raise Exception('mov dst')
        elif op == 6: # IRQ
            self.irq = True
        elif op == 7: # SET
            dst = (ins >> 5) & 7; val = ins & 0x1F
            if dst == 1: self.x = val
            elif dst == 2: self.y = val
            elif dst == 4: self.setdir(val & 1)
            else: raise Exception('set dst')
        if stall:
            self.stalled = True; self.cycle += 1; return
        self.stalled = False
        self.pc = WRAP_TARGET if self.pc == WRAP and next_pc == self.pc + 1 else next_pc
        self.delay = dly
        self.cycle += 1

# ------------------------------------------------------------------ helpers
STOP_HOST, STOP_DEV = 6, 14

def frame_words(payload, stop_loops):
    w = [((8 * len(payload) - 1) << 16) | stop_loops]
    for i in range(0, len(payload), 4):
        v = 0
        for j in range(4):
            v = (v << 8) | (payload[i + j] if i + j < len(payload) else 0)
        w.append((~v) & 0xFFFFFFFF)
    return w

def bits_of(payload):
    return ''.join(format(b, '08b') for b in payload)

def wave(bits, stop_low, start):
    """list of (t0, low_cycles) for a frame starting at cycle `start`."""
    lows = []; t = start
    for b in bits:
        lows.append((t, 8 if b == '1' else 24)); t += 32
    lows.append((t, stop_low))
    return lows, t + stop_low       # end of stop-bit low phase

def ext_from(lows):
    return lambda cyc: any(t0 <= cyc < t0 + d for t0, d in lows)

def pulses(events):
    out = []
    for i in range(0, len(events) - 1, 2):
        assert events[i][1] == 'drive' and events[i + 1][1] == 'release', events[i:i + 2]
        out.append((events[i][0], events[i + 1][0] - events[i][0]))
    return out

def check_tx_pulses(pl, payload, stop_low, label):
    bits = bits_of(payload)
    assert len(pl) == len(bits) + 1, (label, len(pl), len(bits))
    for n, (b, (t0, low)) in enumerate(zip(bits, pl)):
        assert low == (8 if b == '1' else 24), f'{label}: bit {n} low {low}'
        if n: assert t0 - pl[n - 1][0] == 32, f'{label}: bit {n} period {t0 - pl[n - 1][0]}'
    assert pl[-1][0] - pl[-2][0] == 32, f'{label}: stop period {pl[-1][0] - pl[-2][0]}'
    assert pl[-1][1] == stop_low, f'{label}: stop low {pl[-1][1]} want {stop_low}'

class Device:
    """CPU model for the device role: answers the first byte with the remaining
    bit count after `lat` cycles, queues the reply `lat` cycles after the
    frame's last word."""
    def __init__(self, sm, cmd_len, reply_for, lat=10):
        self.sm, self.cmd_len, self.reply_for, self.lat = sm, cmd_len, reply_for, lat
        self.got = []; self.need = None; self.pending = []; self.frames = []; self.aborts = 0
    def tick(self):
        sm = self.sm
        for t, act in list(self.pending):
            if sm.cycle >= t:
                act(); self.pending.remove((t, act))
        while sm.rxf:
            w = sm.rxf.pop(0)
            if sm.irq:                       # word from an aborted frame
                sm.irq = False; self.aborts += 1; self.got = []; self.need = None
                continue
            if self.need is None:
                n = self.cmd_len(w & 0xFF)
                rest = (n - 1) * 8 + 1 if n > 0 else 0x10000
                self.got = [w & 0xFF]; self.need = (rest + 7) // 8
                self.pending.append((sm.cycle + self.lat, lambda r=rest: sm.txf.append(r - 1)))
            else:
                self.got.append(w & 0xFF); self.need -= 1
                if self.need == 0:
                    cmd = self.got[:-1]; self.frames.append((sm.cycle, cmd))
                    rep = self.reply_for(cmd)
                    if rep: self.pending.append((sm.cycle + self.lat, lambda r=rep: sm.txf.extend(frame_words(r, STOP_DEV))))
                    self.need = None; self.got = []

def run(sm, cycles, cpu=None):
    for _ in range(cycles):
        sm.step()
        if cpu: cpu.tick()

N64_LEN = {0x00: 1, 0x01: 1, 0xFF: 1, 0x02: 3, 0x03: 35}
cmd_len = lambda c: N64_LEN.get(c, -1)

# ------------------------------------------------------------------ TX timing
for payload, stop, label in [([0x01], STOP_HOST, 'host poll'),
                             ([0x05, 0x00, 0x02], STOP_DEV, 'device identity'),
                             ([0xA5, 0x00, 0xFF, 0x7F], STOP_DEV, 'device poll reply'),
                             (list(range(33)), STOP_DEV, '33-byte pak read reply'),
                             ([0x03, 0xC0, 0x1B] + [0x01] * 32, STOP_HOST, '35-byte pak write')]:
    sm = SM(); run(sm, 20)
    words = frame_words(payload, stop)
    # feed like the CPU does: as FIFO space allows
    for _ in range(8 * len(payload) * 32 + 300):
        while words and len(sm.txf) < FIFO_DEPTH: sm.txf.append(words.pop(0))
        sm.step()
    check_tx_pulses(pulses(sm.events), payload, 2 + stop, label)
    assert sm.idle() and not sm.txf and not sm.rxf, f'{label}: not idle / echoed'
    print(f'TX ok: {label}: {len(payload)} bytes, stop low {2 + stop} cycles')

# ------------------------------------------------------------------ device role
POLL_REPLY = [0xA5, 0x00, 0xFF, 0x7F]
def device_txn(cmd, label, lat=10, reply=POLL_REPLY):
    sm = SM()
    lows, stop_end = wave(bits_of(cmd), 8, 40)
    console_stop_done = stop_end + 16            # console stop bit = 1 us low + 2 us high
    sm.ext_low = ext_from(lows)
    dev = Device(sm, cmd_len, lambda c: reply, lat=lat)
    run(sm, stop_end + 32 * 8 * (len(reply) + 2), dev)
    assert dev.frames and dev.frames[0][1] == cmd, f'{label}: decoded {dev.frames}'
    pl = pulses(sm.events)
    check_tx_pulses(pl, reply, 2 + STOP_DEV, label)
    gap = pl[0][0] - console_stop_done
    assert sm.idle()
    return gap / CYC_US

g = device_txn([0x01], 'poll')
assert 0.5 <= g <= 2.5, f'reply gap {g} us'
print(f'DEV ok: poll answered {g:.2f} us after the console stop bit (OEM ~1-3 us)')
g = device_txn([0x00], 'info', reply=[0x05, 0x00, 0x02])
print(f'DEV ok: info answered {g:.2f} us after stop bit')
g = device_txn([0x02, 0x80, 0x01], 'pak read', reply=[0x80] * 32 + [0xB8])
print(f'DEV ok: 3-byte pak read decoded, 33-byte reply after {g:.2f} us')
g = device_txn([0x03, 0xC0, 0x1B] + [0x01] * 32, 'pak write', reply=[0xEB])
print(f'DEV ok: 35-byte pak write decoded, CRC reply after {g:.2f} us')

# CPU latency margin for the bit count (first byte ends in 0 and in 1)
for cmd in ([0x01], [0x00], [0xFF]):
    worst = 0
    for lat in range(0, 40):
        try:
            device_txn(cmd, 'lat', lat=lat); worst = lat
        except AssertionError:
            break
    assert worst >= 12, f'cmd {cmd[0]:02x}: count latency margin only {worst} cycles'
    print(f'DEV ok: cmd 0x{cmd[0]:02x} tolerates {worst / CYC_US:.2f} us CPU latency for the bit count')

# console timing tolerance: +-0.25 us on every low phase and bit period
import random
random.seed(64)
for trial in range(200):
    cmd = [random.choice([0x00, 0x01, 0xFF])]
    lows = []; t = 40
    for b in bits_of(cmd) + 's':
        base = 8 if b in '1s' else 24
        lows.append((t, base + random.randint(-2, 2))); t += 32 + random.randint(-2, 2)
    sm = SM(); sm.ext_low = ext_from(lows)
    dev = Device(sm, cmd_len, lambda c: POLL_REPLY)
    run(sm, t + 32 * 40, dev)
    assert dev.frames and dev.frames[0][1] == cmd and dev.aborts == 0, (trial, cmd, dev.frames)
print('DEV ok: 200 polls with +-0.25 us console timing jitter decoded')

# back-to-back polls (console polls again 100 us later)
sm = SM(); l1, e1 = wave(bits_of([0x01]), 8, 40); l2, e2 = wave(bits_of([0x01]), 8, e1 + 32 * 34 + 800)
sm.ext_low = ext_from(l1 + l2); dev = Device(sm, cmd_len, lambda c: POLL_REPLY)
run(sm, e2 + 32 * 40, dev)
assert len(dev.frames) == 2 and len(pulses(sm.events)) == 2 * 33 and dev.aborts == 0
print('DEV ok: back-to-back polls, two replies')

# runt pulse (0.5 us glitch) at idle -> abort, no reply, then a real poll works
sm = SM(); lg = [(40, 4)]; lp, ep = wave(bits_of([0x01]), 8, 400)
sm.ext_low = ext_from(lg + lp); dev = Device(sm, cmd_len, lambda c: POLL_REPLY)
run(sm, ep + 32 * 40, dev)
assert dev.aborts == 1 and len(dev.frames) == 1 and len(pulses(sm.events)) == 33, (dev.aborts, dev.frames)
print('DEV ok: glitch aborted, following poll answered')

# truncated pak write (console stops after 10 bytes) -> abort, no reply
sm = SM(); lt, et = wave(bits_of([0x03, 0xC0, 0x1B] + [0] * 7), 0, 40)
sm.ext_low = ext_from(lt[:-1]); dev = Device(sm, cmd_len, lambda c: [0xEB])
run(sm, et + 32 * 20, dev)
assert dev.aborts == 1 and not dev.frames and not sm.events and sm.idle()
print('DEV ok: truncated frame aborted, no reply')

# unknown command: count 0xFFFF -> runs to the gap abort, no reply
sm = SM(); lu, eu = wave(bits_of([0x42, 0x11, 0x22]), 8, 40)
sm.ext_low = ext_from(lu); dev = Device(sm, cmd_len, lambda c: [0x00])
run(sm, eu + 32 * 20, dev)
assert dev.aborts == 1 and not dev.frames and not sm.events and sm.idle()
print('DEV ok: unknown command ignored')

# ------------------------------------------------------------------ host role
def host_txn(reply_bits, reply_delay, rx_len, label, slow_rise=0):
    sm = SM(); run(sm, 20)
    sm.txf += frame_words([0x01], STOP_HOST)
    state = {'lows': None}
    def ext(cyc):
        rel = [c for c, e in sm.events if e == 'release']
        if state['lows'] is None and len(rel) == 9:
            state['lows'], _ = wave(reply_bits, 16, rel[-1] + slow_rise + reply_delay)
            state['rise'] = rel[-1] + slow_rise
        if state['lows'] is None: return False
        if cyc < state['rise']: return True
        return any(t0 <= cyc < t0 + d for t0, d in state['lows'])
    sm.ext_low = ext
    got, need = [], None
    for _ in range(32 * 9 + 32 * 8 * (rx_len + 2) + 400):
        sm.step()
        while sm.rxf:
            w = sm.rxf.pop(0)
            assert not sm.irq, f'{label}: abort'
            if need is None:
                need = rx_len; sm.txf.append((rx_len - 1) * 8 + 1 - 1)
            got.append(w & 0xFF); need -= 1
    pl = pulses(sm.events)
    check_tx_pulses(pl[:9], [0x01], 2 + STOP_HOST, label)
    assert len(pl) == 9, f'{label}: host drove the line after its command'
    assert bytes(got[:rx_len]) == bytes(int(reply_bits[i:i + 8], 2) for i in range(0, 8 * rx_len, 8)), (label, got)
    assert sm.idle() and not sm.irq
    print(f'HOST ok: {label}')

host_txn(bits_of(POLL_REPLY), 16, 4, 'poll, reply 2 us after stop bit')
host_txn(bits_of(POLL_REPLY), 400, 4, 'poll, reply 50 us after stop bit')
host_txn(bits_of(POLL_REPLY), 16, 4, 'poll, slow pull-up (1.5 us rise)', slow_rise=12)

print('ALL OK')
