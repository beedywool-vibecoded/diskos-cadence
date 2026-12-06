# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 diskOS contributors
"""This fork's over-the-air updates, end to end without a Disc (docs/OTA.md).

A release bundle (the six GitHub assets tools/ota-release.sh makes) is checked twice:
- by the read-only verifier (payload/diskos-verify.sh) in a sandbox that mimics /etc/diskos-ota, as boot runs it;
- by the UI's own code (ui/ota.c, built for the host by ui/tests/ota_stage_test.c) against a local fake of the GitHub
  releases API: the release lookup, then download + verify + stage into a sandbox /usr/data/updates.
It must accept the fork's bundle and refuse an upstream-signed one, a tampered mq_ui, a lower epoch and an
upstream tag.

The bundle: DISKOS_OTA_RELEASE_DIR (a dry run of tools/ota-release.sh, checked against payload/diskos-root.pub.pem =
the key the installer bakes). Without it, a throwaway root and leaf key sign a bundle here (the same mechanics, a
key that is not the fork's).
"""
import hashlib
import http.server
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[1]
PAYLOAD = ROOT / 'payload'
UPSTREAM = Path(__file__).resolve().parent / 'fixtures' / 'upstream-ota-v1.2.3'
NAMES = ('keyauthz', 'keyauthz.sig', 'leafpub.pem', 'update.manifest', 'update.manifest.sig', 'mq_ui')


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def kv(path, key):
    for line in Path(path).read_text().splitlines():
        if line.startswith(key + '='):
            return line[len(key) + 1:]
    return None


def openssl(*args):
    subprocess.run(['openssl', *map(str, args)], check=True, capture_output=True, timeout=20)


def elf(tag):
    data = bytearray(256)
    data[:6] = b'\x7fELF\x01\x01'
    data[18:20] = b'\x08\x00'
    return bytes(data) + tag


class Release:
    """The fork's bundle under the Disc's local names (keyauthz, ..., mq_ui), and the root public key to trust."""

    def __init__(self, work):
        self.dir = work / 'ours'
        self.dir.mkdir()
        rel = os.environ.get('DISKOS_OTA_RELEASE_DIR')
        if rel:
            for n in NAMES:
                shutil.copyfile(Path(rel) / ('diskos-ota-' + n), self.dir / n)
            self.rootpub = PAYLOAD / 'diskos-root.pub.pem'
            self.real = True
        else:
            root, leaf = work / 'root.key', work / 'leaf.key'
            openssl('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', root)
            openssl('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', leaf)
            self.rootpub = work / 'root.pub.pem'
            openssl('pkey', '-in', root, '-pubout', '-out', self.rootpub)
            openssl('pkey', '-in', leaf, '-pubout', '-out', self.dir / 'leafpub.pem')
            (self.dir / 'mq_ui').write_bytes(elf(b'fork-1.0.0'))
            (self.dir / 'keyauthz').write_text('diskos-keyauthz-v1\nkeyid=leaf1\nkeyepoch=1\nrole=tier-a\n'
                                               f'pubkey_sha256={sha(self.dir / "leafpub.pem")}\n')
            (self.dir / 'update.manifest').write_text(
                'diskos-update-v1\ncomponent=mq_ui\nepoch=1\nversion=1.0.0\n'
                f'size={(self.dir / "mq_ui").stat().st_size}\nsha256={sha(self.dir / "mq_ui")}\nchannel=stable\n')
            openssl('dgst', '-sha256', '-sign', root, '-out', self.dir / 'keyauthz.sig', self.dir / 'keyauthz')
            openssl('dgst', '-sha256', '-sign', leaf, '-out', self.dir / 'update.manifest.sig', self.dir / 'update.manifest')
            self.real = False
        self.version = kv(self.dir / 'update.manifest', 'version')
        self.epoch = int(kv(self.dir / 'update.manifest', 'epoch'))
        self.tag = 'dc-' + self.version

    def variant(self, work, name, edit):
        d = work / name
        shutil.copytree(self.dir, d)
        edit(d)
        return d


def upstream_bundle(work, mq_ui_from=None):
    """Upstream's real v1.2.3 release metadata (signed with upstream's keys). Its 6.6 MB mq_ui is not in the tree: give
    it with DISKOS_OTA_UPSTREAM_MQ_UI (the release asset diskos-ota-mq_ui), else an ELF stand-in of the signed size
    takes its place (the root signature check refuses the bundle before the binary is ever looked at)."""
    d = work / 'upstream'
    if d.exists():
        return d
    d.mkdir()
    for n in NAMES[:-1]:
        shutil.copyfile(UPSTREAM / n, d / n)
    real = os.environ.get('DISKOS_OTA_UPSTREAM_MQ_UI')
    if real:
        shutil.copyfile(real, d / 'mq_ui')
    else:
        size = int(kv(d / 'update.manifest', 'size'))
        stand_in = elf(b'upstream-stand-in')
        (d / 'mq_ui').write_bytes(stand_in + bytes(size - len(stand_in)))
    return d


class Sandbox:
    """A stand-in for the Disc's /etc/diskos-ota (read-only rootfs) and /usr/data."""

    def __init__(self, work, rootpub, min_key=1, min_ui=1):
        self.root = work / 'disc'
        ro = self.root / 'etc' / 'diskos-ota'
        ro.mkdir(parents=True)
        shutil.copyfile(rootpub, ro / 'root.pub.pem')
        (ro / 'epochs').write_text(f'MIN_KEY_EPOCH={min_key}\nMIN_UI_EPOCH={min_ui}\n')
        shutil.copyfile(PAYLOAD / 'diskos-verify.sh', ro / 'diskos-verify.sh')
        (self.root / 'data').mkdir()
        (self.root / 'operstate').write_text('up\n')
        self.ro = ro

    def verify(self, bundle, floor_ui=None):
        floor = floor_ui if floor_ui is not None else kv(self.ro / 'epochs', 'MIN_UI_EPOCH')
        p = subprocess.run(['sh', str(self.ro / 'diskos-verify.sh'), str(self.ro / 'root.pub.pem'), '1', str(floor),
                            str(bundle), str(Path(bundle) / 'mq_ui')], capture_output=True, text=True, timeout=60)
        return p.returncode, (p.stdout + p.stderr).strip()


class FakeGitHub:
    """GET /latest -> release JSON; GET /download/<tag>/<asset> -> the file. Serves whatever `releases` holds."""

    def __init__(self):
        self.releases = {}          # tag -> bundle dir (local names)
        self.latest = None
        fake = self

        class H(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                if self.path == '/latest' and fake.latest:
                    tag = fake.latest
                    assets = [{'name': 'diskos-ota-' + n, 'size': 1} for n in NAMES] if tag in fake.releases else []
                    body = json.dumps({'tag_name': tag, 'name': 'Release ' + tag, 'assets': assets}).encode()
                    return self.reply(200, body)
                parts = self.path.split('/')
                if len(parts) == 4 and parts[1] == 'download' and parts[2] in fake.releases \
                        and parts[3].startswith('diskos-ota-') and parts[3][11:] in NAMES:
                    return self.reply(200, (fake.releases[parts[2]] / parts[3][11:]).read_bytes())
                self.reply(404, b'not found')

            def reply(self, code, body):
                self.send_response(code)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        self.httpd = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.url = f'http://127.0.0.1:{self.httpd.server_address[1]}'
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def close(self):
        self.httpd.shutdown()
        self.httpd.server_close()


@unittest.skipUnless(shutil.which('openssl') and shutil.which('sha256sum'), 'needs openssl and sha256sum')
class VerifierTests(unittest.TestCase):
    """payload/diskos-verify.sh, as boot and the UI run it, with the sandbox's root key and floors."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='ota-fork-')
        self.work = Path(self.tmp.name)
        self.rel = Release(self.work)
        self.disc = Sandbox(self.work, self.rel.rootpub)

    def tearDown(self):
        self.tmp.cleanup()

    def test_fork_bundle_is_accepted(self):
        rc, out = self.disc.verify(self.rel.dir)
        self.assertEqual(rc, 0, out)
        self.assertIn(f'version={self.rel.version} epoch={self.rel.epoch}', out)

    def test_real_release_uses_the_baked_key(self):
        if not self.rel.real:
            self.skipTest('DISKOS_OTA_RELEASE_DIR not set')
        self.assertEqual((self.disc.ro / 'root.pub.pem').read_bytes(), (PAYLOAD / 'diskos-root.pub.pem').read_bytes())
        self.assertNotEqual(sha(PAYLOAD / 'diskos-root.pub.pem'), sha(UPSTREAM / 'upstream-root.pub.pem'))

    def test_upstream_signed_bundle_is_rejected(self):
        rc, out = self.disc.verify(upstream_bundle(self.work, self.rel.dir), floor_ui=1)
        self.assertEqual(rc, 1, out)
        self.assertIn('authz: root signature invalid', out)

    def test_upstream_fixture_is_genuine(self):
        """The fixture really is upstream-signed: upstream's own key accepts its chain (with the real binary, all of it)."""
        d = upstream_bundle(self.work)
        p = subprocess.run(['sh', str(PAYLOAD / 'diskos-verify.sh'), str(UPSTREAM / 'upstream-root.pub.pem'), '1', '8',
                            str(d), str(d / 'mq_ui')], capture_output=True, text=True, timeout=60)
        if os.environ.get('DISKOS_OTA_UPSTREAM_MQ_UI'):
            self.assertEqual(p.returncode, 0, p.stderr)
        else:
            self.assertEqual(p.returncode, 1)
            self.assertIn('binary sha256 mismatch', p.stderr)   # got past both signatures

    def test_tampered_mq_ui_is_rejected(self):
        def flip(d):
            b = bytearray((d / 'mq_ui').read_bytes())
            b[-1] ^= 0x01
            (d / 'mq_ui').write_bytes(bytes(b))
        rc, out = self.disc.verify(self.rel.variant(self.work, 'tampered', flip))
        self.assertEqual(rc, 1, out)
        self.assertIn('binary sha256 mismatch', out)

    def test_tampered_manifest_is_rejected(self):
        def bump(d):
            m = (d / 'update.manifest').read_text().replace(f'epoch={self.rel.epoch}\n', f'epoch={self.rel.epoch + 100}\n')
            (d / 'update.manifest').write_text(m)
        rc, out = self.disc.verify(self.rel.variant(self.work, 'reepoched', bump))
        self.assertEqual(rc, 1, out)
        self.assertIn('leaf signature invalid', out)

    def test_lower_epoch_is_rejected(self):
        rc, out = self.disc.verify(self.rel.dir, floor_ui=self.rel.epoch + 1)
        self.assertEqual(rc, 1, out)
        self.assertIn('downgrade', out)

    def test_substituted_leaf_key_is_rejected(self):
        def swap(d):
            k = self.work / 'other.key'
            openssl('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', k)
            openssl('pkey', '-in', k, '-pubout', '-out', d / 'leafpub.pem')
            openssl('dgst', '-sha256', '-sign', k, '-out', d / 'update.manifest.sig', d / 'update.manifest')
        rc, out = self.disc.verify(self.rel.variant(self.work, 'swapped', swap))
        self.assertEqual(rc, 1, out)
        self.assertIn('substituted key', out)


HARNESS = ROOT / 'ui' / 'tests' / 'ota_stage_test.c'


@unittest.skipUnless(shutil.which('openssl') and shutil.which('wget') and shutil.which('gcc'), 'needs openssl, wget, gcc')
class UiStageTests(unittest.TestCase):
    """ui/ota.c on the host: lookup + download + verify + stage from a fake GitHub API into a sandbox Disc."""

    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix='ota-harness-')
        cls.exe = Path(cls.build.name) / 'ota_stage_test'
        cfg = Path(cls.build.name) / 'cfg'
        ui = ROOT / 'ui'
        subprocess.run(['gcc', '-g', '-O1', '-D_GNU_SOURCE', '-DSYSTEM_CORE_ONLY', f'-DCFG_PATH="{cfg}/diskos.conf"',
                        f'-DCFG_DIR="{cfg}"', f'-DLEGACY_CONF="{cfg}/n1"', f'-DLEGACY_SWIPE="{cfg}/n2"', f'-I{ui}',
                        str(ui / 'ota.c'), str(ui / 'system.c'), str(ui / 'config.c'), str(ui / 'ota_policy.c'), str(ui / 'playgate.c'),
                        str(HARNESS), '-pthread', '-o', str(cls.exe)], check=True, capture_output=True, timeout=300)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='ota-ui-')
        self.work = Path(self.tmp.name)
        self.rel = Release(self.work)
        self.disc = Sandbox(self.work, self.rel.rootpub)
        self.gh = FakeGitHub()
        self.gh.releases[self.rel.tag] = self.rel.dir
        self.gh.latest = self.rel.tag

    def tearDown(self):
        self.gh.close()
        self.tmp.cleanup()

    def run_harness(self, *args):
        p = subprocess.run([str(self.exe), args[0], str(self.disc.root), self.gh.url + '/latest', self.gh.url + '/download',
                            *args[1:]], capture_output=True, text=True, timeout=120)
        self.assertEqual(p.returncode, 0, p.stderr)
        return p.stdout.strip()

    def stage(self, tag, running='0.9.0'):
        return self.run_harness('stage', running, tag)

    def test_lookup_finds_the_fork_release(self):
        self.assertEqual(self.run_harness('fetch'), f'tag={self.rel.tag} bundle=1')

    def test_lookup_ignores_an_upstream_tag(self):
        self.gh.releases['v1.2.3'] = upstream_bundle(self.work, self.rel.dir)
        self.gh.latest = 'v1.2.3'
        self.assertEqual(self.run_harness('fetch'), 'tag=v1.2.3 bundle=0')
        self.assertIn('rc=BAD', self.stage('v1.2.3'))                      # and the tag is never staged

    def test_fork_bundle_is_staged(self):
        out = self.stage(self.rel.tag)
        self.assertEqual(out, f'rc=OK version={self.rel.version} pending=1 pending_version={self.rel.version}')
        pending = self.disc.root / 'data' / 'updates' / 'pending'
        self.assertEqual(sha(pending / 'mq_ui'), sha(self.rel.dir / 'mq_ui'))
        self.assertEqual((pending / 'ready').read_text(), f'version={self.rel.version}\nepoch={self.rel.epoch}\n')

    def test_upstream_signed_bundle_is_refused(self):
        self.gh.releases['dc-1.2.3'] = upstream_bundle(self.work, self.rel.dir)
        self.gh.latest = 'dc-1.2.3'
        self.assertEqual(self.stage('dc-1.2.3'), 'rc=SIG version= pending=0 pending_version=')

    def test_tampered_mq_ui_is_refused(self):
        def flip(d):
            b = bytearray((d / 'mq_ui').read_bytes())
            b[len(b) // 2] ^= 0x40
            (d / 'mq_ui').write_bytes(bytes(b))
        self.gh.releases[self.rel.tag] = self.rel.variant(self.work, 'tampered', flip)
        self.assertEqual(self.stage(self.rel.tag), 'rc=BAD version= pending=0 pending_version=')

    def test_lower_epoch_than_accepted_is_refused(self):
        upd = self.disc.root / 'data' / 'updates'
        upd.mkdir(mode=0o700)
        (upd / 'accepted').write_text(f'version=0.9.0\nepoch={self.rel.epoch}\n')   # floor becomes epoch + 1
        self.assertEqual(self.stage(self.rel.tag), 'rc=OLDER version= pending=0 pending_version=')

    def test_lower_epoch_than_baked_floor_is_refused(self):
        (self.disc.ro / 'epochs').write_text(f'MIN_KEY_EPOCH=1\nMIN_UI_EPOCH={self.rel.epoch + 1}\n')
        self.assertEqual(self.stage(self.rel.tag), 'rc=OLDER version= pending=0 pending_version=')

    def test_same_version_is_not_offered_again(self):
        self.assertEqual(self.stage(self.rel.tag, running=self.rel.version), 'rc=OLDER version= pending=0 pending_version=')


if __name__ == '__main__':
    unittest.main()
