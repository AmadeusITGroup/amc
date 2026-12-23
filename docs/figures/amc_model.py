#!/usr/bin/env python3
"""
Python model of the index and of the storage bookkeeping of amc::HashTable
(transcribed function by function from hashtable.hpp / hashtabledetails.hpp).

It models what decides WHERE things go and what the lookups read:
  - hash mixing with the salt (MixHash, SpreadSalt, NextSalt, MulFold), FingerprintOf, counter classes
  - the group headers: 12 fingerprints + 8 saturating 4 bits overflow counters
  - FreeIndexPos / CommitIndexPos / uncommitIndexPos / findInIndex + findPastHome / DenseIndexPosOf
  - sizing: MaxSizeOfGroups, GroupCountFor, GrowthGroupCountFor, NextCapacity
  - dense storage: positions, occupancy bytes, free list of holes, _end, heap().first, growth, range erase, clear,
    compact (shrink_to_fit), reserve, rehash, max_load_factor
  - flat storage: slots in the index, preferred blocks, rehashFlat (with its fast path when the index doubles or
    quadruples), erase by iterator (the key hashed to know whether the element is in its home group), range erase, clear

It does not model: element construction/destruction, exceptions, allocators, ASan annotations, SmallHashMap inline state.
"""
import random

M64 = (1 << 64) - 1
K_MIX = 0x9E3779B97F4A7C15
K_SPREAD = 0x9DDFEA08EB382D69
LANES = 12
POS_STRIDE = 16
SAT = 15
LOAD_UNIT = 65536
DEFAULT_MAX_LOAD = int(0.75 * LOAD_UNIT)          # 49152
MIN_MAX_LOAD_F, MAX_MAX_LOAD_F = 0.0625, 0.875
MAX_QUADRUPLED_GROUPS = 16
CLEAR_BY_ELEMENT_GROUPS = 16
NONE32 = (1 << 32) - 1                            # kNone for a 32 bits size type
MAX_POSITIONS32 = NONE32 - 1
ALIVE, END = 1, 2


# ----------------------------------------------------------------------------- hashing
def mul_fold(a, b):
    p = (a & M64) * (b & M64)
    return (p & M64) ^ (p >> 64)


def spread_salt(salt):
    return (salt * K_SPREAD) & M64


def next_salt(seq_index, nth):
    """nth-th salt (1-based) drawn by the thread whose sequence index is seq_index (0 for the first thread)."""
    count = ((seq_index + 1) << 32) + nth
    s = (mul_fold(count, K_MIX) >> 48) & 0xFFFF
    return s if s != 0 else 1


def salt_after_move(salt):
    return (salt + 0x9E37) & 0xFFFF


def mix_salted(h, spread):
    return mul_fold((h & M64) ^ spread, K_MIX)


def mix_avalanching_dense(h):
    v = h & M64
    return ((v >> 24) | (v << 40)) & M64


def mix_avalanching_flat(h, spread):
    p = ((h & M64) * (((spread << 1) + K_MIX) & M64)) & M64
    return ((p >> 32) | (p << 32)) & M64


K_FLAT_END_BYTE = 1


def fingerprint_of(h, flat=False):
    """hash_details::FingerprintOf<kFlat>: the high byte, 0 (an empty slot) becoming 8 and, in flat storage, 1 (the byte
    of the end sentinel) becoming 9, so that both keep their class."""
    fp = (h >> 56) & 0xFF
    if fp == 0:
        return 8
    return 9 if flat and fp == K_FLAT_END_BYTE else fp


def block_of(h, nb_blocks):
    return ((h >> 56) * nb_blocks) >> 8


# ----------------------------------------------------------------------------- sizing
def max_load_of(ml):
    clamped = min(ml, MAX_MAX_LOAD_F) if ml > MIN_MAX_LOAD_F else MIN_MAX_LOAD_F
    return int(clamped * LOAD_UNIT)


def max_size_of_groups(nb_groups, max_load):
    nb_slots = nb_groups * LANES
    return (nb_slots >> 16) * max_load + (((nb_slots & 0xFFFF) * max_load) >> 16)


class MaxSizeExceeded(Exception):
    pass


def group_count_for(n, mlf, max_groups):
    g = 1
    while max_size_of_groups(g, mlf) < n:
        if g == max_groups:
            raise MaxSizeExceeded()
        g *= 2
    return g


def group_count_for_buckets(n, min_buckets, mlf, max_groups):
    g = group_count_for(n, mlf, max_groups)
    while g * LANES < min_buckets:
        if g == max_groups:
            raise MaxSizeExceeded()
        g *= 2
    return g


def growth_group_count_for(n, mlf, max_groups, quadrupled):
    g = 1
    while max_size_of_groups(g, mlf) < n:
        if g >= max_groups:
            raise MaxSizeExceeded()
        g = min(g * (4 if g < quadrupled else 2), max_groups)
    return g


def next_capacity(cap):
    new = 4 if cap < 4 else 2 * cap
    new = min(new, MAX_POSITIONS32)
    if new <= cap:
        raise MaxSizeExceeded()
    return new


def alive_byte_count(cap):
    return (cap + 1 + 7) & ~7


MAX_GROUPS32 = 1 << 27


# ----------------------------------------------------------------------------- index
# hash_details::NextGroup: the group probed after 'g', the nb_probed-th group of the probe sequence (the home group is
# the first): triangular steps 1, 2, 3...
def next_group(g, nb_probed, mask):
    return (g + nb_probed) & mask


class Index:
    """Group headers. fp[g*12 + lane] = fingerprint (0 = empty); ctr[g*8 + cls] = overflow counter."""

    def __init__(self, nb_groups, flat=False):
        self.n = nb_groups
        self.mask = nb_groups - 1
        self.flat = flat
        self.fp = bytearray(nb_groups * LANES)
        self.ctr = bytearray(nb_groups * 8)

    def match(self, g, fp):
        base = g * LANES
        row = self.fp
        return [l for l in range(LANES) if row[base + l] == fp]

    def empties(self, g):
        return self.match(g, 0)

    def fulls(self, g):
        base = g * LANES
        row = self.fp
        return [l for l in range(LANES) if row[base + l] != 0]

    def counter(self, g, fp):
        return self.ctr[g * 8 + (fp & 7)]

    # TableBase::FreeIndexPos
    def free_index_pos(self, h, block_lanes=LANES):
        g = h & self.mask
        empt = self.empties(g)
        if empt:
            nb_blocks = LANES // block_lanes
            if nb_blocks > 1:
                b = block_of(h, nb_blocks) * block_lanes
                pref = [l for l in empt if b <= l < b + block_lanes]
                empt = pref if pref else empt
            return g * POS_STRIDE + empt[0]
        nb_probed = 1
        while True:
            g = next_group(g, nb_probed, self.mask)
            nb_probed += 1
            empt = self.empties(g)
            if empt:
                return g * POS_STRIDE + empt[0]

    # TableBase::CommitIndexPos
    def commit(self, index_pos, h):
        fp = fingerprint_of(h, self.flat)
        g = index_pos // POS_STRIDE
        self.fp[g * LANES + index_pos % POS_STRIDE] = fp
        x = h & self.mask
        nb_probed = 1
        while x != g:
            i = x * 8 + (fp & 7)
            if self.ctr[i] != SAT:
                self.ctr[i] += 1
            x = next_group(x, nb_probed, self.mask)
            nb_probed += 1

    # HashTable::uncommitIndexPos ; returns the number of decrements lost by saturated counters
    def uncommit(self, index_pos, h):
        g = index_pos // POS_STRIDE
        i = g * LANES + index_pos % POS_STRIDE
        fp = self.fp[i]
        self.fp[i] = 0
        lost = 0
        x = h & self.mask
        nb_probed = 1
        while x != g:
            j = x * 8 + (fp & 7)
            if self.ctr[j] == SAT:
                lost += 1
            else:
                self.ctr[j] -= 1
            x = next_group(x, nb_probed, self.mask)
            nb_probed += 1
        return lost

    # HashTable::findInIndex + findPastHome ; key_at(g, lane) -> key ; returns (g, lane, groups_read) or (None, None, r)
    def find(self, h, key, key_at):
        g = h & self.mask
        fp = fingerprint_of(h, self.flat)
        reads = 1
        for lane in self.match(g, fp):
            if key_at(g, lane) == key:
                return g, lane, reads
        if self.counter(g, fp) == 0:
            return None, None, reads
        assert self.mask != 0, "an overflow is only counted in an index of 2 groups at least"
        nb_visited = 1
        while True:
            g = next_group(g, nb_visited, self.mask)
            reads += 1
            for lane in self.match(g, fp):
                if key_at(g, lane) == key:
                    return g, lane, reads
            if self.counter(g, fp) == 0:
                break
            nb_visited += 1
            if not (nb_visited <= self.mask):
                break
        return None, None, reads


EMPTY_INDEX = Index(1)   # stands for hash_details::kEmptyIndex (never written)


# ----------------------------------------------------------------------------- dense storage (HashMap / HashSet)
class DenseTable:
    def __init__(self, hash_fn, max_load=DEFAULT_MAX_LOAD):
        self.hash_fn = hash_fn            # key -> mixed 64 bits hash (what hashOf returns)
        self.idx = EMPTY_INDEX            # _pGroups
        self.pos_of = []                  # positions of the buckets: pos_of[g*12 + lane]
        self.size = 0
        self.max_load = max_load
        self.end = 0
        self.free_head = NONE32
        self.slots = None                 # heap().pSlots: list of keys (None = no element), or links for holes
        self.link = None
        self.alive = None
        self.max_size = 0                 # heap().maxSize
        self.cap = 0
        self.first = 0
        self.stats = dict(index_builds=0, storage_grows=0, same_size_rebuilds=0)

    # ---- state
    def has_index(self):
        return self.slots is not None

    def group_count(self):
        return self.idx.mask + 1

    def needs_growth(self):
        return self.size >= self.max_size or (self.free_head == NONE32 and self.end == self.cap)

    def _key_at(self, g, lane):
        return self.slots[self.pos_of[g * LANES + lane]]

    # ---- lookup
    def find(self, key):
        h = self.hash_fn(key)
        g, lane, reads = self.idx.find(h, key, self._key_at)
        if g is None:
            return None, reads
        return self.pos_of[g * LANES + lane], reads

    def contains(self, key):
        return self.find(key)[0] is not None

    # ---- free positions
    def _peek_free(self):
        if self.free_head != NONE32:
            return self.free_head, self.link[self.free_head], True
        return self.end, NONE32, False

    def _commit_free(self, pos, nxt, is_hole):
        self.alive[pos] = ALIVE
        if is_hole:
            self.free_head = nxt
            if pos < self.first:
                self.first = pos
        else:
            self.alive[pos + 1] = END
            self.end += 1

    def _free_position(self, pos):
        a = self.alive
        if self.size == 0:
            a[pos] = 0
            a[self.end] = 0
            a[0] = END
            self.end = 0
            self.free_head = NONE32
            self.first = 0
            return
        if pos + 1 == self.end:
            a[self.end] = 0
            a[pos] = END
            self.end = pos
            return
        self.link[pos] = self.free_head
        self.free_head = pos
        a[pos] = 0
        if pos == self.first:
            self.first = pos + self._skip_holes(pos)

    def _skip_holes(self, pos):
        d = 0
        while self.alive[pos + d] == 0:
            d += 1
        return d

    # ---- growth
    def _growth_group_count(self, n):
        return max(growth_group_count_for(n, self.max_load, MAX_GROUPS32, MAX_QUADRUPLED_GROUPS), self.group_count())

    def _build_index(self, nb_groups):
        idx = Index(nb_groups)
        pos_of = [0] * (nb_groups * LANES)
        for pos in range(self.end):                       # indexAllElements
            if self.alive[pos] != 0:
                h = self.hash_fn(self.slots[pos])
                ip = idx.free_index_pos(h)
                pos_of[(ip // POS_STRIDE) * LANES + ip % POS_STRIDE] = pos
                idx.commit(ip, h)
        self.stats['index_builds'] += 1
        if nb_groups == self.group_count() and self.has_index():
            self.stats['same_size_rebuilds'] += 1
        return idx, pos_of

    def _install_index(self, built):
        self.idx, self.pos_of = built
        self.max_size = max_size_of_groups(self.idx.n, self.max_load)

    def _grow_storage(self, new_cap):
        old_alive = self.alive
        new_alive = bytearray(alive_byte_count(new_cap))
        if old_alive is not None:
            new_alive[:self.end + 1] = old_alive[:self.end + 1]
            self.slots = self.slots + [None] * (new_cap - self.cap)
            self.link = self.link + [None] * (new_cap - self.cap)
        else:
            new_alive[0] = END
            self.slots = [None] * new_cap
            self.link = [None] * new_cap
        self.alive = new_alive
        self.cap = new_cap
        self.stats['storage_grows'] += 1

    def _rebuild_index(self, nb_groups):
        had = self.has_index()
        built = self._build_index(nb_groups)
        if not had:
            self._grow_storage(next_capacity(0))
        self._install_index(built)

    def _grow(self):                                     # grow() -> growDense()
        storage_full = self.free_head == NONE32 and self.end == self.cap
        if self.size < self.max_size:
            self._grow_storage(next_capacity(self.cap))
        elif not storage_full:
            self._rebuild_index(self._growth_group_count(self.size + 1))
        else:
            built = self._build_index(self._growth_group_count(self.size + 1))
            self._grow_storage(next_capacity(self.cap))
            self._install_index(built)

    # ---- insertion (findOrInsert): returns (pos, inserted)
    def insert(self, key):
        h = self.hash_fn(key)
        g, lane, _ = self.idx.find(h, key, self._key_at)
        if g is not None:
            return self.pos_of[g * LANES + lane], False
        if self.needs_growth():
            self._grow()
        ip = self.idx.free_index_pos(h)
        pos, nxt, is_hole = self._peek_free()
        self.slots[pos] = key
        self._commit_free(pos, nxt, is_hole)
        self.pos_of[(ip // POS_STRIDE) * LANES + ip % POS_STRIDE] = pos
        self.idx.commit(ip, h)
        self.size += 1
        return pos, True

    # ---- erasure
    def _index_pos_of(self, pos, h):                     # TableSizing::DenseIndexPosOf
        fp = fingerprint_of(h)
        g = h & self.idx.mask
        guard = 0
        while True:
            for lane in self.idx.match(g, fp):
                if self.pos_of[g * LANES + lane] == pos:
                    return g * POS_STRIDE + lane
            guard += 1
            g = next_group(g, guard, self.idx.mask)
            assert guard <= self.idx.n, "DenseIndexPosOf would not terminate"

    def _uncommit(self, ip, h):
        lost = self.idx.uncommit(ip, h)
        for _ in range(lost):
            if self.max_size != 0:
                self.max_size -= 1

    def _erase_with(self, pos, ip, h):
        self.slots[pos] = None
        self.size -= 1
        self._free_position(pos)
        self._uncommit(ip, h)

    def erase_key(self, key):
        h = self.hash_fn(key)
        g, lane, _ = self.idx.find(h, key, self._key_at)
        if g is None:
            return 0
        self._erase_with(self.pos_of[g * LANES + lane], g * POS_STRIDE + lane, h)
        return 1

    def erase_pos(self, pos):
        """erase(iterator): returns the position of the next element (None = end())."""
        nxt = self._next_pos(pos)
        h = self.hash_fn(self.slots[pos])
        self._erase_with(pos, self._index_pos_of(pos, h), h)
        return nxt

    # ---- iteration (positions)
    def begin_pos(self):
        if self.size == 0:
            return None
        return self.first

    def _next_pos(self, pos):
        pos += 1
        if self.alive[pos] != ALIVE:
            if self.alive[pos] == 0:
                pos += self._skip_holes(pos)
            if self.alive[pos] != ALIVE:
                return None
        return pos

    def keys(self):
        out = []
        p = self.begin_pos()
        while p is not None:
            out.append(self.slots[p])
            p = self._next_pos(p)
        return out

    # ---- clear
    def _clear_element_by_element(self):
        nb_groups = self.group_count()
        full = max_size_of_groups(nb_groups, self.max_load)
        if self.size * CLEAR_BY_ELEMENT_GROUPS >= nb_groups or self.max_size != full:
            return False
        pos = self.first
        left = self.size
        while left != 0:
            if self.alive[pos] == 0:
                pos += self._skip_holes(pos)
            h = self.hash_fn(self.slots[pos])
            self._uncommit(self._index_pos_of(pos, h), h)
            self.slots[pos] = None
            left -= 1
            pos += 1
        if self.max_size != full:
            self.idx = Index(nb_groups)
            self.pos_of = [0] * (nb_groups * LANES)
            self.max_size = full
        return True

    def clear(self):
        cleared = self.has_index() and self._clear_element_by_element()
        if not cleared:
            if self.slots is not None:
                for p in range(self.end):
                    self.slots[p] = None
            if self.has_index():
                n = self.group_count()
                self.idx = Index(n)
                self.pos_of = [0] * (n * LANES)
                self.max_size = max_size_of_groups(n, self.max_load)
        if self.slots is not None:
            for p in range(self.end + 1):
                self.alive[p] = 0
            self.alive[0] = END
        self.first = 0
        self.end = 0
        self.free_head = NONE32
        self.size = 0

    # ---- range erasure: positions [first_pos, stop_pos) ; stop_pos None = end()
    def erase_range(self, first_pos, last_pos):
        if first_pos == last_pos:
            return
        if last_pos is None and first_pos == self.begin_pos():
            self.clear()
            return
        stop = self.end if last_pos is None else last_pos
        free_head = self.free_head
        size = self.size
        pos = first_pos
        while pos < stop:
            if self.alive[pos] == 0:
                pos += self._skip_holes(pos)
                if pos >= stop:
                    break
            h = self.hash_fn(self.slots[pos])
            # freeInRange
            self.slots[pos] = None
            size -= 1
            self.link[pos] = free_head
            free_head = pos
            self.alive[pos] = 0
            self._uncommit(self._index_pos_of(pos, h), h)
            pos += 1
        # shrinkEndAfterRange
        if free_head != NONE32 and free_head + 1 == self.end:
            self.alive[self.end] = 0
            self.alive[free_head] = END
            self.end = free_head
            free_head = self.link[free_head]
        # finishRangeErasure
        self.free_head = free_head
        self.size = size
        if first_pos == self.first:
            self.first = stop

    # ---- reserve / rehash / shrink_to_fit / max_load_factor
    def reserve(self, count):
        if count == 0:
            return
        had = self.has_index()
        new_index = (not had) or self.max_size < count
        nb_groups = max(group_count_for(max(count, self.size), self.max_load, MAX_GROUPS32), self.group_count())
        built = self._build_index(nb_groups) if new_index else None
        if self.cap < count:
            self._grow_storage(count)
        if built is not None:
            self._install_index(built)

    def rehash(self, count):
        if count == 0 and self.size == 0:
            self.__init__(self.hash_fn, self.max_load)
            return
        nb_groups = group_count_for_buckets(self.size, count, self.max_load, MAX_GROUPS32)
        if (not self.has_index()) or nb_groups != self.group_count() or \
                self.max_size != max_size_of_groups(self.group_count(), self.max_load):
            self._rebuild_index(nb_groups)

    def shrink_to_fit(self):
        nb_groups = group_count_for(self.size, self.max_load, MAX_GROUPS32)
        if self.size == 0:
            self.__init__(self.hash_fn, self.max_load)
        elif self.size != self.cap or (not self.has_index()) or self.group_count() != nb_groups:
            self._compact(self.size, nb_groups)

    def _compact(self, new_cap, nb_groups):
        idx = Index(nb_groups)
        pos_of = [0] * (nb_groups * LANES)
        nb_indexed = 0
        for pos in range(self.end):
            if self.alive[pos] != 0:
                h = self.hash_fn(self.slots[pos])
                ip = idx.free_index_pos(h)
                pos_of[(ip // POS_STRIDE) * LANES + ip % POS_STRIDE] = nb_indexed
                nb_indexed += 1
                idx.commit(ip, h)
        new_slots = [self.slots[p] for p in range(self.end) if self.alive[p] != 0]
        nb_moved = len(new_slots)
        self.slots = new_slots + [None] * (new_cap - nb_moved)
        self.link = [None] * new_cap
        self.cap = new_cap
        self.first = 0
        self.end = nb_moved
        self.free_head = NONE32
        self.alive = bytearray(alive_byte_count(new_cap))
        for p in range(nb_moved):
            self.alive[p] = ALIVE
        self.alive[nb_moved] = END
        self.idx, self.pos_of = idx, pos_of
        self.max_size = max_size_of_groups(nb_groups, self.max_load)

    def set_max_load_factor(self, ml):
        old = self.max_load
        self.max_load = max_load_of(ml)
        if self.has_index():
            old_max = self.max_size
            old_full = max_size_of_groups(self.group_count(), old)
            lost = old_full - old_max if old_full > old_max else 0
            full = max_size_of_groups(self.group_count(), self.max_load)
            self.max_size = full - lost if full > lost else 0
            if full < self.size:
                self._rebuild_index(group_count_for(self.size, self.max_load, MAX_GROUPS32))

    # ---- invariants
    def check(self):
        if self.slots is None:
            assert self.size == 0 and self.end == 0 and self.cap == 0 and self.idx is EMPTY_INDEX
            return
        a = self.alive
        assert len(a) == alive_byte_count(self.cap) and len(a) % 8 == 0
        alive_pos = [p for p in range(self.end) if a[p] == ALIVE]
        assert len(alive_pos) == self.size, (len(alive_pos), self.size)
        assert all(a[p] in (0, ALIVE) for p in range(self.end))
        assert a[self.end] == END, "end byte"
        assert all(a[p] == 0 for p in range(self.end + 1, len(a))), "bytes after the end byte are zero"
        if self.size:
            assert self.first == alive_pos[0], ("first", self.first, alive_pos[0])
        # free list = exactly the holes below _end
        holes = [p for p in range(self.end) if a[p] == 0]
        seen = []
        p = self.free_head
        while p != NONE32:
            seen.append(p)
            p = self.link[p]
            assert len(seen) <= self.cap
        assert sorted(seen) == holes, ("free list", sorted(seen), holes)
        if self.size == 0:
            assert self.end == 0 and self.free_head == NONE32
        assert self.size <= self.cap and self.end <= self.cap
        check_index(self.idx, lambda g, l: self.slots[self.pos_of[g * LANES + l]], self.hash_fn, self.size)
        # each bucket position refers to a distinct alive slot
        refs = sorted(self.pos_of[g * LANES + l] for g in range(self.idx.n) for l in self.idx.fulls(g))
        assert refs == alive_pos
        full = max_size_of_groups(self.idx.n, self.max_load)
        assert self.max_size <= full


def check_index(idx, key_at, hash_fn, size, exact=None):
    """Index invariants: fingerprints, and overflow counters (exact, or upper bounds once saturated)."""
    expect = [0] * (idx.n * 8)
    count = 0
    for g in range(idx.n):
        for lane in idx.fulls(g):
            count += 1
            h = hash_fn(key_at(g, lane))
            fp = fingerprint_of(h, idx.flat)
            assert idx.fp[g * LANES + lane] == fp, "fingerprint"
            x = h & idx.mask
            steps = 0
            while x != g:
                expect[x * 8 + (fp & 7)] += 1
                steps += 1
                x = next_group(x, steps, idx.mask)
                assert steps < idx.n
    assert count == size, (count, size)
    for i in range(idx.n * 8):
        c = idx.ctr[i]
        if c == SAT:
            continue                      # saturated: unknown, an upper bound by construction
        assert c >= expect[i], ("counter below the overflows", i, c, expect[i])
        if exact is None or exact:
            # a counter which never saturated is exact; one which went through 15 and came back cannot exist
            assert c == expect[i], ("counter not exact", i, c, expect[i])


# ----------------------------------------------------------------------------- flat storage (FlatHashMap / FlatHashSet)
class FlatTable:
    def __init__(self, hash_fn, max_load=DEFAULT_MAX_LOAD, block_lanes=4):
        self.hash_fn = hash_fn
        self.block_lanes = block_lanes    # 4 for slots <= 16 bytes, 2 for <= 32 bytes, else 1
        self.idx = EMPTY_INDEX
        self.slots = None                 # heap().pSlots : nbGroups * 12 keys
        self.size = 0
        self.max_load = max_load
        self.max_size = 0
        self.stats = dict(rehashes=0, same_size_rebuilds=0, moved=0, fast_moves=0, slow_moves=0)

    def has_index(self):
        return self.slots is not None

    def group_count(self):
        return self.idx.mask + 1

    def needs_growth(self):
        return self.size >= self.max_size

    def _key_at(self, g, lane):
        return self.slots[g * LANES + lane]

    def find(self, key):
        h = self.hash_fn(key)
        g, lane, reads = self.idx.find(h, key, self._key_at)
        if g is None:
            return None, reads
        return g * POS_STRIDE + lane, reads

    def contains(self, key):
        return self.find(key)[0] is not None

    def _growth_group_count(self, n):
        quadrupled = MAX_QUADRUPLED_GROUPS if self.block_lanes == 4 else 0    # slots of at most 16 bytes
        return max(growth_group_count_for(n, self.max_load, MAX_GROUPS32, quadrupled), self.group_count())

    # rehashFlat
    def _rehash(self, nb_groups):
        old_idx, old_slots = self.idx, self.slots
        had = self.has_index()
        idx = Index(nb_groups, flat=True)
        slots = [None] * (nb_groups * LANES)
        bl = self.block_lanes
        nb_blocks = LANES // bl
        if had:
            old_count = old_idx.mask + 1
            if nb_groups == old_count:
                self.stats['same_size_rebuilds'] += 1
            if nb_groups in (2 * old_count, 4 * old_count):
                ratio = nb_groups // old_count
                for g in range(old_count):
                    full = old_idx.fulls(g)
                    if not full:
                        continue
                    empties = [idx.empties(g + k * old_count) for k in range(ratio)]
                    for lane in full:
                        key = old_slots[g * LANES + lane]
                        h = self.hash_fn(key)
                        k = (h // old_count) % ratio
                        if (h & old_idx.mask) == g and empties[k]:
                            lanes = empties[k]
                            if nb_blocks > 1:
                                b = block_of(h, nb_blocks) * bl
                                pref = [l for l in lanes if b <= l < b + bl]
                                lanes = pref if pref else lanes
                            l2 = lanes[0]
                            empties[k] = [l for l in empties[k] if l != l2]
                            new_g = g + k * old_count
                            idx.fp[new_g * LANES + l2] = fingerprint_of(h, True)
                            slots[new_g * LANES + l2] = key
                            self.stats['fast_moves'] += 1
                        else:
                            ip = idx.free_index_pos(h, bl)
                            slots[(ip // POS_STRIDE) * LANES + ip % POS_STRIDE] = key
                            idx.commit(ip, h)
                            empties = [idx.empties(g + k2 * old_count) for k2 in range(ratio)]
                            self.stats['slow_moves'] += 1
            else:
                for g in range(old_count):
                    for lane in old_idx.fulls(g):
                        key = old_slots[g * LANES + lane]
                        h = self.hash_fn(key)
                        ip = idx.free_index_pos(h, bl)
                        slots[(ip // POS_STRIDE) * LANES + ip % POS_STRIDE] = key
                        idx.commit(ip, h)
            self.stats['moved'] += self.size
        self.idx, self.slots = idx, slots
        self.max_size = max_size_of_groups(nb_groups, self.max_load)
        self.stats['rehashes'] += 1

    def insert(self, key):
        h = self.hash_fn(key)
        g, lane, _ = self.idx.find(h, key, self._key_at)
        if g is not None:
            return g * POS_STRIDE + lane, False
        if self.needs_growth():
            self._rehash(self._growth_group_count(self.size + 1))
        ip = self.idx.free_index_pos(h, self.block_lanes)
        self.slots[(ip // POS_STRIDE) * LANES + ip % POS_STRIDE] = key
        self.idx.commit(ip, h)
        self.size += 1
        return ip, True

    def _uncommit(self, ip, h):
        lost = self.idx.uncommit(ip, h)
        for _ in range(lost):
            if self.max_size != 0:
                self.max_size -= 1

    def erase_key(self, key):
        h = self.hash_fn(key)
        g, lane, _ = self.idx.find(h, key, self._key_at)
        if g is None:
            return 0
        self.slots[g * LANES + lane] = None
        self.size -= 1
        self._uncommit(g * POS_STRIDE + lane, h)
        return 1

    def erase_at(self, ip):
        """erase(iterator): prepareErase (the key hashed, but in an index of a single group), then eraseWith."""
        g, lane = ip // POS_STRIDE, ip % POS_STRIDE
        assert self.idx.fp[g * LANES + lane] != 0
        key = self.slots[g * LANES + lane]
        h = None if self.idx.mask == 0 else self.hash_fn(key)
        at_home = h is None or (h & self.idx.mask) == g
        self.slots[g * LANES + lane] = None
        self.size -= 1
        if at_home:
            self.idx.fp[g * LANES + lane] = 0
        else:
            self._uncommit(ip, h)

    def positions(self):
        return [g * POS_STRIDE + l for g in range(self.idx.n) for l in self.idx.fulls(g)] if self.slots else []

    def keys(self):
        return [self.slots[(ip // POS_STRIDE) * LANES + ip % POS_STRIDE] for ip in self.positions()]

    def clear(self):
        if self.has_index():
            n = self.group_count()
            self.idx = Index(n, flat=True)
            self.slots = [None] * (n * LANES)
            self.max_size = max_size_of_groups(n, self.max_load)
        self.size = 0

    def erase_range(self, first_ip, last_ip):
        """eraseFlatRange: index positions [first_ip, last_ip) ; last_ip None = end()."""
        nb = self.group_count()
        if last_ip is None:
            last_ip = nb * POS_STRIDE
        if first_ip == last_ip:
            return
        g_first, lane_first = first_ip // POS_STRIDE, first_ip % POS_STRIDE
        g_last, lane_last = last_ip // POS_STRIDE, last_ip % POS_STRIDE
        if g_last == nb:
            is_begin = lane_first == 0 or not [l for l in self.idx.fulls(g_first) if l < lane_first]
            if is_begin:
                for g in range(g_first):
                    if self.idx.fulls(g):
                        is_begin = False
                        break
            if is_begin:
                self.clear()
                return
        end_group = g_last + 1 if lane_last != 0 else g_last
        mask = self.idx.mask
        for g in range(g_first, end_group):
            full = self.idx.fulls(g)
            if g == g_first and lane_first != 0:
                full = [l for l in full if l >= lane_first]
            if g == g_last:
                full = [l for l in full if l < lane_last]
            for lane in full:
                ip = g * POS_STRIDE + lane
                key = self.slots[g * LANES + lane]
                h = 0 if mask == 0 else self.hash_fn(key)
                at_home = mask == 0 or (h & mask) == g
                self.slots[g * LANES + lane] = None
                self.size -= 1
                if at_home:
                    self.idx.fp[g * LANES + lane] = 0
                else:
                    self._uncommit(ip, h)

    def reserve(self, count):
        if count == 0:
            return
        had = self.has_index()
        new_index = (not had) or self.max_size < count
        nb_groups = max(group_count_for(max(count, self.size), self.max_load, MAX_GROUPS32), self.group_count())
        if new_index:
            self._rehash(nb_groups)

    def rehash(self, count):
        if count == 0 and self.size == 0:
            self.__init__(self.hash_fn, self.max_load, self.block_lanes)
            return
        nb_groups = group_count_for_buckets(self.size, count, self.max_load, MAX_GROUPS32)
        if (not self.has_index()) or nb_groups != self.group_count() or \
                self.max_size != max_size_of_groups(self.group_count(), self.max_load):
            self._rehash(nb_groups)

    def set_max_load_factor(self, ml):
        old = self.max_load
        self.max_load = max_load_of(ml)
        if self.has_index():
            old_max = self.max_size
            old_full = max_size_of_groups(self.group_count(), old)
            lost = old_full - old_max if old_full > old_max else 0
            full = max_size_of_groups(self.group_count(), self.max_load)
            self.max_size = full - lost if full > lost else 0
            if full < self.size:
                self._rehash(group_count_for(self.size, self.max_load, MAX_GROUPS32))

    def check(self):
        if self.slots is None:
            assert self.size == 0
            return
        for g in range(self.idx.n):
            for l in range(LANES):
                assert (self.idx.fp[g * LANES + l] != 0) == (self.slots[g * LANES + l] is not None)
        check_index(self.idx, self._key_at, self.hash_fn, self.size)
        assert self.max_size <= max_size_of_groups(self.idx.n, self.max_load)
