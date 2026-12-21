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


python_curve = SimpleNamespace(compute_xonly_pubkey=compute_xonly_pubkey, sign_schnorr=sign_schnorr,
                               verify_schnorr=verify_schnorr, lift_x=_lift_x)


def _native():
    """libsecp256k1, the library of Bitcoin Core, built from the sources of our Core (src/secp256k1), when it is
    beside the engine: a BIP340 check there takes about 0.05 ms, here about 3 ms (21 Dec 2026). Same answers, byte for
    byte: tests/test_courbe_native.py compares both. Without the library, the plain Python above is used."""
    import ctypes
    import os
    from pathlib import Path
    names = ("libsecp256k1.so.6", "libsecp256k1.so", "libsecp256k1-6.dll", "libsecp256k1.dll", "secp256k1.dll")
    import sys
    here = Path(__file__).resolve().parent
    folders = [here, here / "native", here.parent / "native"]
    if getattr(sys, "_MEIPASS", None):  # the frozen worker: --add-binary puts the library beside its modules
        folders[:0] = [Path(sys._MEIPASS), Path(sys._MEIPASS) / "native"]
    places = [os.environ.get("PGN_SECP256K1", "")]
    places += [str(folder / name) for folder in folders for name in names]
    for place in places:
        if place and Path(place).is_file():
            try:
                library = ctypes.CDLL(place)
                break
            except OSError:
                continue
    else:
        return None
    pointer, size, buffer = ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p
    for name, arguments in (("secp256k1_context_create", [ctypes.c_uint]),
                            ("secp256k1_keypair_create", [pointer, buffer, buffer]),
                            ("secp256k1_keypair_xonly_pub", [pointer, buffer, ctypes.POINTER(ctypes.c_int), buffer]),
                            ("secp256k1_xonly_pubkey_serialize", [pointer, buffer, buffer]),
                            ("secp256k1_xonly_pubkey_parse", [pointer, buffer, buffer]),
                            ("secp256k1_schnorrsig_sign32", [pointer, buffer, buffer, buffer, buffer]),
                            ("secp256k1_schnorrsig_verify", [pointer, buffer, buffer, size, buffer])):
        function = getattr(library, name)
        function.argtypes = arguments
        function.restype = pointer if name == "secp256k1_context_create" else ctypes.c_int
    context = library.secp256k1_context_create(1)  # SECP256K1_CONTEXT_NONE
    if not context:
        return None

    def keypair(secret):
        _secret(secret)  # the same refusals as above, before the library sees the bytes
        pair = ctypes.create_string_buffer(96)
        if library.secp256k1_keypair_create(context, pair, secret) != 1:
            raise ValueError("Invalid witness scalar")
        return pair

    def native_xonly_pubkey(secret):
        pair, public, parity, out = keypair(secret), ctypes.create_string_buffer(64), ctypes.c_int(), ctypes.create_string_buffer(32)
        library.secp256k1_keypair_xonly_pub(context, public, ctypes.byref(parity), pair)
        library.secp256k1_xonly_pubkey_serialize(context, out, public)
        return out.raw, bool(parity.value)

    def native_sign(secret, message, aux=bytes(32)):
        if type(message) is not bytes or len(message) != 32 or type(aux) is not bytes or len(aux) != 32:
            return python_curve.sign_schnorr(secret, message, aux)  # only 32-byte digests are signed here; others stay exact
        pair, signature = keypair(secret), ctypes.create_string_buffer(64)
        if library.secp256k1_schnorrsig_sign32(context, signature, message, pair, aux) != 1:
            raise ValueError("Invalid witness nonce")
        return signature.raw

    def native_verify(public, signature, message):
        if type(public) is not bytes or len(public) != 32 or type(signature) is not bytes or len(signature) != 64:
            return False
        if type(message) is not bytes:
            return python_curve.verify_schnorr(public, signature, message)
        point = ctypes.create_string_buffer(64)
        if library.secp256k1_xonly_pubkey_parse(context, point, public) != 1:
            return False
        return library.secp256k1_schnorrsig_verify(context, signature, message, len(message), point) == 1

    def native_lift(raw):
        if type(raw) is not bytes or len(raw) != 32:
            return None
        point = ctypes.create_string_buffer(64)
        return raw if library.secp256k1_xonly_pubkey_parse(context, point, raw) == 1 else None

    return SimpleNamespace(compute_xonly_pubkey=native_xonly_pubkey, sign_schnorr=native_sign,
                           verify_schnorr=native_verify, lift_x=native_lift, library=place)


try:
    native_curve = _native()
except (AttributeError, OSError, ValueError):
    native_curve = None
if native_curve is not None:
    compute_xonly_pubkey = native_curve.compute_xonly_pubkey
    sign_schnorr = native_curve.sign_schnorr
    verify_schnorr = native_curve.verify_schnorr
secp256k1 = SimpleNamespace(GE=SimpleNamespace(
    from_bytes_xonly=native_curve.lift_x if native_curve is not None else _lift_x))
