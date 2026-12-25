"""The running example of the documentation, computed with the model (not drawn by hand)."""
import amc_model as m

SALT = m.next_salt(0, 1)                       # 0xDE45: first table built by the first thread
SPREAD = m.spread_salt(SALT)
KEYS = [2, 3, 12, 14, 17, 22, 23, 37, 42, 43, 50, 63, 92]    # 13 keys whose home group is 1 (of 4 groups)


def H(k):
    return m.mix_salted(k, SPREAD)


def fp(k):
    return m.fingerprint_of(H(k))


def cls(k):
    return fp(k) & 7


def dense(nb=13):
    t = m.DenseTable(H)
    for k in KEYS[:nb]:
        t.insert(k)
    t.check()
    return t


def flat(nb=13):
    t = m.FlatTable(H, block_lanes=4)
    for k in KEYS[:nb]:
        t.insert(k)
    t.check()
    return t


if __name__ == '__main__':
    print('salt 0x%04X' % SALT)
    for k in KEYS + [57, 20, 800]:
        h = H(k)
        print('key %4d  h=%016X  fp=%02X  class=%d  home/4=%d  home/2=%d  block=%d' % (k, h, fp(k), cls(k), h & 3, h & 1, m.block_of(h, 3)))
