"""Compare the C codec/SHA-256 to independent Python standard-library results."""
import ctypes
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile
ROOT=Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as temp:
    library=Path(temp)/'protocol.so'
    subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror','-fPIC','-shared','-I'+str(ROOT/'include'),str(ROOT/'src/protocol.c'),'-o',str(library),'-lcrypto'],check=True)
    lib=ctypes.CDLL(str(library))
    lib.sha256.argtypes=[ctypes.c_void_p,ctypes.c_size_t,ctypes.c_void_p]
    for length in [0,1,3,48,55,56,63,64,65,128,1000]:
        source=os.urandom(length)
        output=ctypes.create_string_buffer(32)
        assert lib.sha256(source,len(source),output)==0
        assert output.raw==hashlib.sha256(source).digest(),length
    lib.frame_pack.argtypes=[ctypes.c_void_p,ctypes.c_uint8,ctypes.c_uint32,ctypes.c_uint32]
    output=ctypes.create_string_buffer(12)
    lib.frame_pack(output,0x15,0x12345678,1002)
    assert output.raw==struct.pack('>HBBII',0xbeef,1,0x15,0x12345678,1002)
    lib.frame_validate.argtypes=[ctypes.c_void_p]
    assert lib.frame_validate(output)==0
    lib.frame_pack(output,0x15,1,65535); assert lib.frame_validate(output)==0
    lib.frame_pack(output,0x15,1,65536); assert lib.frame_validate(output)==6
    print('PASS: SHA-256 cross-check at padding/block boundaries; byte-exact header codec and payload limits')
