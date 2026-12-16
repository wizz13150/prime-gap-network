"""secp256k1 and BIP340 in plain Python, for public scientific witnesses only.

The secret here is a digest of a computation every auditor repeats, not a key that protects
funds. Wallet signatures always stay in the wallet. The interface is the one the autonomous
audit modules expect (compute_xonly_pubkey, sign_schnorr, verify_schnorr, secp256k1.GE).
"""
from hashlib import sha256
from types import SimpleNamespace

P = 2**256 - 2**32 - 977
ORDER = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141
_G = (0x79BE667EF9DCBBAC55A06295CE870B07029BFCDB2DCE28D959F2815B16F81798,
      0x483ADA7726A3C4655DA4FBFC0E1108A8FD17B448A68554199C47D08FFB10D4B8)
_WINDOW = 4


def _tagged(tag, message):
    prefix = sha256(tag).digest()
    return sha256(prefix + prefix + message).digest()


def _double(p):
    x, y, z = p
    if not z:
        return p
    a, b = x * x % P, y * y % P
    c = b * b % P
    d = 2 * ((x + b) * (x + b) - a - c) % P
    e = 3 * a % P
    x3 = (e * e - 2 * d) % P
    return x3, (e * (d - x3) - 8 * c) % P, 2 * y * z % P


def _add(p, q):
    """Jacobian p plus affine q (None: infinity)."""
    if q is None:
        return p
    x1, y1, z1 = p
    if not z1:
        return q[0], q[1], 1
    zz = z1 * z1 % P
    h, r = (q[0] * zz - x1) % P, (q[1] * zz * z1 - y1) % P
    if not h:
        return _double(p) if not r else (1, 1, 0)
    hh = h * h % P
    hhh, v = h * hh % P, x1 * hh % P
    x3 = (r * r - hhh - 2 * v) % P
    return x3, (r * (v - x3) - y1 * hhh) % P, z1 * h % P


def _affine(p):
    if not p[2]:
        return None
    inverse = pow(p[2], -1, P)
    square = inverse * inverse % P
    return p[0] * square % P, p[1] * square * inverse % P


def _table():
    rows, base = [], _G
    for _ in range(0, 256, _WINDOW):
        row, current = [None], (base[0], base[1], 1)
        for _ in range((1 << _WINDOW) - 1):
            row.append(_affine(current))
            current = _add(current, base)
        rows.append(row)
        base = _affine(current)
    return rows


_BASE = None


def _base_mul(k):
    global _BASE
    if _BASE is None:
        _BASE = _table()
    result = (1, 1, 0)
    for row in _BASE:
        result = _add(result, row[k & ((1 << _WINDOW) - 1)])
        k >>= _WINDOW
    return result


def _mul(k, q):
    result = (1, 1, 0)
    for bit in bin(k)[2:]:
        result = _double(result)
        if bit == "1":
            result = _add(result, q)
    return result


def _lift_x(raw):
    if type(raw) is not bytes or len(raw) != 32:
        return None
    x = int.from_bytes(raw, "big")
    if x >= P:
        return None
    square = (x * x * x + 7) % P
    y = pow(square, (P + 1) // 4, P)
    if y * y % P != square:
        return None
    return x, y if not y & 1 else P - y


def _secret(raw):
    if type(raw) is not bytes or len(raw) != 32:
        raise ValueError("Invalid witness scalar")
    value = int.from_bytes(raw, "big")
    if not 0 < value < ORDER:
        raise ValueError("Invalid witness scalar")
    return value


def compute_xonly_pubkey(secret):
    x, y = _affine(_base_mul(_secret(secret)))
    return x.to_bytes(32, "big"), bool(y & 1)


def sign_schnorr(secret, message, aux=bytes(32)):
    d = _secret(secret)
    x, y = _affine(_base_mul(d))
    if y & 1:
        d = ORDER - d
    public = x.to_bytes(32, "big")
    masked = (d ^ int.from_bytes(_tagged(b"BIP0340/aux", aux), "big")).to_bytes(32, "big")
    k = int.from_bytes(_tagged(b"BIP0340/nonce", masked + public + message), "big") % ORDER
    if not k:
        raise ValueError("Invalid witness nonce")
    rx, ry = _affine(_base_mul(k))
    if ry & 1:
        k = ORDER - k
    r = rx.to_bytes(32, "big")
    e = int.from_bytes(_tagged(b"BIP0340/challenge", r + public + message), "big") % ORDER
    return r + ((k + e * d) % ORDER).to_bytes(32, "big")


def verify_schnorr(public, signature, message):
    point = _lift_x(public)
    if point is None or type(signature) is not bytes or len(signature) != 64:
        return False
    r, s = int.from_bytes(signature[:32], "big"), int.from_bytes(signature[32:], "big")
    if r >= P or s >= ORDER:
        return False
    e = int.from_bytes(_tagged(b"BIP0340/challenge", signature[:32] + public + message), "big") % ORDER
    other = _affine(_mul((ORDER - e) % ORDER, point))
    total = _affine(_add(_base_mul(s), other))
    return total is not None and not total[1] & 1 and total[0] == r


secp256k1 = SimpleNamespace(GE=SimpleNamespace(from_bytes_xonly=_lift_x))
