"""Receive verified local WeChat files without touching the client or fetching XML URLs."""
import hashlib
import os
import pathlib
import re
import time
import uuid
import xml.etree.ElementTree as ET

APPMSG_FILE_TYPE = (6 << 32) | 49
MAX_FILE_BYTES = 100 * 1024 * 1024


def parse_file_message(kind, content):
    if kind not in (49, APPMSG_FILE_TYPE) or not isinstance(content, str) or len(content) > 200000:
        return None
    if '<!DOCTYPE' in content.upper() or '<!ENTITY' in content.upper():
        return None
    try:
        root = ET.fromstring(content)
        app = root.find('appmsg') if root.tag == 'msg' else None
        if app is None or app.findtext('type') != '6':
            return None
        name = app.findtext('title', '')
        size = int(app.findtext('appattach/totallen', '-1'))
        md5 = (app.findtext('appattach/filemd5') or app.findtext('md5') or '').lower()
        if not name.strip() or len(name) > 240 or not 0 <= size <= MAX_FILE_BYTES or not re.fullmatch(r'[a-f0-9]{32}', md5):
            return None
        return {'name': name, 'bytes': size, 'md5': md5}
    except (ValueError, ET.ParseError):
        return None


def safe_name(name):
    name = re.sub(r'[\x00-\x1f\x7f<>:"/\\|?*]', '_', name).strip(' .')[:180]
    if not name or name in ('.', '..'):
        name = 'attachment'
    if re.fullmatch(r'(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\..*)?', name, re.I):
        name = '_' + name
    return name


def contained(path, base):
    try:
        if not path.resolve().is_relative_to(base.resolve()):
            return False
        for node in (path, *path.parents):
            if node.is_symlink() or getattr(node, 'is_junction', lambda: False)():
                return False
            if node == base:
                return True
    except OSError:
        pass
    return False


def digest_file(path, limit=MAX_FILE_BYTES):
    md5, sha, size = hashlib.md5(), hashlib.sha256(), 0
    with path.open('rb') as stream:
        while chunk := stream.read(1024 * 1024):
            size += len(chunk)
            if size > limit:
                raise RuntimeError('FILE_TOO_LARGE')
            md5.update(chunk)
            sha.update(chunk)
    return size, md5.hexdigest(), sha.hexdigest()


def stage_local_file(account, destination_root, file_id, metadata):
    if not re.fullmatch(r'[a-f0-9]{64}', file_id):
        raise ValueError('INVALID_FILE_REFERENCE')
    account, destination_root = pathlib.Path(account), pathlib.Path(destination_root)
    folder = destination_root / file_id
    destination = folder / safe_name(metadata['name'])
    if not contained(destination, destination_root):
        raise PermissionError('FILE_STAGE_LINK_REJECTED')
    def result(path, sha):
        return {'name': metadata['name'], 'bytes': metadata['bytes'], 'md5': metadata['md5'],
                'sha256': sha, 'path': str(path.resolve()), 'status': 'ready'}
    if destination.exists():
        size, md5, sha = digest_file(destination)
        if size != metadata['bytes'] or md5 != metadata['md5']:
            raise RuntimeError('FILE_STAGE_INTEGRITY_FAILED')
        return result(destination, sha)
    # Only the selected account's file stores, never paths or URLs from message XML.
    roots = [account / 'msg' / 'file', account / 'FileStorage' / 'File']
    visited, hashed = 0, 0
    deadline = time.monotonic() + 10
    for source_root in roots:
        if not source_root.is_dir() or not contained(source_root, account):
            continue
        for current, dirs, names in os.walk(source_root, followlinks=False):
            dirs[:] = sorted((d for d in dirs if contained(pathlib.Path(current) / d, account)), reverse=True)
            for name in sorted(names, key=lambda n: (n != safe_name(metadata['name']), n)):
                visited += 1
                if visited > 20000 or time.monotonic() > deadline:
                    raise RuntimeError('FILE_LOCAL_SCAN_LIMIT')
                source = pathlib.Path(current) / name
                if name.lower().endswith(('.tmp', '.part', '.download', '.crdownload')) or not contained(source, account):
                    continue
                try:
                    if source.stat().st_size != metadata['bytes']:
                        continue
                    hashed += metadata['bytes']
                    if hashed > 300 * 1024 * 1024:
                        raise RuntimeError('FILE_LOCAL_SCAN_LIMIT')
                    size, md5, _ = digest_file(source, metadata['bytes'])
                    if size != metadata['bytes'] or md5 != metadata['md5']:
                        continue
                    folder.mkdir(parents=True, exist_ok=True)
                    if not contained(destination, destination_root):
                        raise PermissionError('FILE_STAGE_LINK_REJECTED')
                    temp = folder / ('.receive-' + uuid.uuid4().hex + '.tmp')
                    try:
                        with source.open('rb') as src, temp.open('xb') as dst:
                            copied = 0
                            while chunk := src.read(1024 * 1024):
                                copied += len(chunk)
                                if copied > metadata['bytes']:
                                    raise RuntimeError('FILE_SOURCE_STILL_CHANGING')
                                dst.write(chunk)
                        size, md5, sha = digest_file(temp, metadata['bytes'])
                        if size != metadata['bytes'] or md5 != metadata['md5']:
                            raise RuntimeError('FILE_SOURCE_STILL_CHANGING')
                        if not contained(destination, destination_root):
                            raise PermissionError('FILE_STAGE_LINK_REJECTED')
                        os.replace(temp, destination)
                        return result(destination, sha)
                    finally:
                        temp.unlink(missing_ok=True)
                except FileNotFoundError:
                    continue
    raise FileNotFoundError('FILE_NOT_DOWNLOADED')
