"""Pinned OpenSSH detached-signature adapter. Production has no trust roots."""
import base64
import hashlib
from pathlib import Path
import subprocess
import tempfile

NAMESPACE = 'chipcae-checker-lock'
ALLOWED_SIGNERS_SHA256 = 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855'
PRODUCTION_ALLOWED_SIGNERS = Path(__file__).with_name('allowed_signers')


class TrustError(ValueError):
    def __init__(self, code, reason):
        super().__init__(reason)
        self.code = code


def signed_message(method, capability_version, digest):
    return b'chipcae-checker-lock/1\0' + method.encode() + b'\0' + capability_version.encode() + b'\0' + digest.encode('ascii')


class SSHTrustVerifier:
    def __init__(self, allowed_signers=PRODUCTION_ALLOWED_SIGNERS):
        self.allowed_signers = Path(allowed_signers)

    def verify(self, message, signatures):
        allowed = self.allowed_signers.read_bytes()
        if hashlib.sha256(allowed).hexdigest() != ALLOWED_SIGNERS_SHA256:
            raise TrustError('INTEGRITY_FAILED', 'allowed_signers digest')
        if not allowed or not signatures or len(signatures) < 2:
            raise TrustError('UNSUPPORTED', 'missing dual signatures or trust roots')
        roots = {}
        for line in allowed.decode('ascii').splitlines():
            identity, kind, key = line.split()
            if identity in roots or kind != 'ssh-ed25519':
                raise TrustError('INTEGRITY_FAILED', 'ambiguous trust roots')
            roots[identity] = hashlib.sha256(base64.b64decode(key, validate=True)).hexdigest()
        verified = []
        with tempfile.TemporaryDirectory() as tmp:
            # Verify precisely the bytes whose digest was pinned, avoiding file replacement races.
            pin = Path(tmp)/'allowed_signers'
            pin.write_bytes(allowed)
            for index, signature in enumerate(signatures):
                identity = signature['identity']
                role = signature['role']
                if identity not in roots or role not in ('solver', 'verifier') or identity != role:
                    raise TrustError('UNSUPPORTED', 'untrusted identity or role')
                path = Path(tmp)/str(index)
                path.write_text(signature['signature'], encoding='ascii')
                process = subprocess.run(['ssh-keygen', '-Y', 'verify', '-f', str(pin),
                                          '-I', identity, '-n', NAMESPACE, '-s', str(path)],
                                         input=message, capture_output=True, timeout=10)
                if process.returncode:
                    raise TrustError('INTEGRITY_FAILED', 'signature verification failed')
                verified.append(dict(identity=identity, role=role, key=roots[identity]))
        return verified
