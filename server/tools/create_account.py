"""Print an accounts.txt row; password is read without echo."""
import argparse
import getpass
import hashlib
import secrets
p = argparse.ArgumentParser()
p.add_argument('identity')
p.add_argument('role', type=int, choices=(1, 2))
a = p.parse_args()
if not a.identity.isascii() or not 1 <= len(a.identity) <= 31 or any(c.isspace() for c in a.identity):
    p.error('identity must be 1..31 ASCII characters without whitespace')
salt = secrets.token_bytes(16)
password = getpass.getpass('Password/secret: ')
print(a.identity, a.role, salt.hex(), hashlib.sha256(salt+password.encode()).hexdigest())
print('Provision the salt to this client through --salt.', file=__import__('sys').stderr)
