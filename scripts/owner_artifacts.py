"""Task-bound immutable output snapshots and native WeChat file receipts."""
import pathlib,hashlib,re,xml.etree.ElementTree as ET

APPMSG_FILE_TYPE=(6<<32)|49
MAX_FILE_BYTES=20*1024*1024
EXTENSIONS={'.html','.htm','.txt','.md','.pdf','.png','.jpg','.jpeg','.webp','.gif','.zip','.pptx','.xlsx','.docx','.csv','.json','.js','.css','.py','.svg'}


def file_receipt(kind,content):
    if kind not in (49,APPMSG_FILE_TYPE) or not content or len(content)>200000 or '<!DOCTYPE' in content.upper() or '<!ENTITY' in content.upper():return None
    try:
        root=ET.fromstring(content);app=root.find('appmsg') if root.tag=='msg' else None
        if app is None or app.findtext('type')!='6':return None
        name=app.findtext('title','');size=int(app.findtext('appattach/totallen','0'))
        md5=(app.findtext('appattach/filemd5') or app.findtext('md5') or '').lower()
        if not name or len(name)>240 or size<=0 or size>MAX_FILE_BYTES or not re.fullmatch('[a-f0-9]{32}',md5):return None
        uploaded=bool(app.findtext('appattach/attachid','').strip() and app.findtext('appattach/cdnattachurl','').strip())
        return {'fileName':name,'fileBytes':size,'fileMd5':md5,'fileUploaded':uploaded}
    except (ET.ParseError,ValueError):return None


def unlinked(path,base):
    if not path.resolve().is_relative_to(base.resolve()):return False
    for node in (path,*path.parents):
        if node.is_symlink() or getattr(node,'is_junction',lambda:False)():return False
        if node==base:return True
    return False


def prepare(root,tools,job):
    if job['state']!='completed' or not tools.get('bridge_root') or not re.fullmatch('[a-f0-9]{32}',job.get('bridge_message_id','')):return []
    runs=pathlib.Path(tools['bridge_root'])/'shared/runs'
    directory=runs/job['bridge_message_id']/'outputs'
    if not directory.is_dir() or not unlinked(directory,runs):return []
    wanted={'.html','.htm'} if re.search('html|网页',job.get('task',''),re.I) else None
    candidates=[p for p in sorted(directory.rglob('*')) if p.is_file() and unlinked(p,runs) and p.suffix.lower() in EXTENSIONS and (not wanted or p.suffix.lower() in wanted) and 0<p.stat().st_size<=MAX_FILE_BYTES and len(p.name)<=120 and not re.search(r'[\r\n<>`|]',p.name)][:4]
    files=[]
    for source in candidates:
        raw=source.read_bytes();sha=hashlib.sha256(raw).hexdigest();mid=hashlib.md5(raw).hexdigest()
        aid=hashlib.sha256((source.relative_to(directory).as_posix()+'\0'+sha).encode()).hexdigest()
        folder=pathlib.Path(root)/'state/artifacts/outgoing'/sha;folder.mkdir(parents=True,exist_ok=True)
        destination=folder/source.name
        if not unlinked(destination,folder.parent):raise PermissionError('ARTIFACT_STAGE_LINK_REJECTED')
        if destination.exists():
            if destination.read_bytes()!=raw:raise PermissionError('ARTIFACT_STAGE_CHANGED')
        else:
            temp=destination.with_suffix(destination.suffix+'.tmp');temp.write_bytes(raw);temp.replace(destination)
        files.append({'id':aid,'name':source.name,'bytes':len(raw),'sha256':sha,'md5':mid,'path':str(destination.resolve()),'state':'pending'})
    return files


def verified_snapshot(root,artifact):
    base=pathlib.Path(root)/'state/artifacts/outgoing'
    path=pathlib.Path(artifact['path'])
    if not path.is_file() or not unlinked(path,base) or path.parent.name!=artifact['sha256'] or path.name!=artifact['name']:raise PermissionError('ARTIFACT_PATH_REJECTED')
    raw=path.read_bytes()
    if len(raw)!=artifact['bytes'] or hashlib.sha256(raw).hexdigest()!=artifact['sha256'] or hashlib.md5(raw).hexdigest()!=artifact['md5']:raise PermissionError('ARTIFACT_BYTES_CHANGED')
    return artifact
