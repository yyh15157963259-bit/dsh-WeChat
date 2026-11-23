"""Native SNS text prepare/submit/check. Never automatically retries a POST."""
from __future__ import annotations
import argparse, hashlib, importlib, json, os, re, sys, time, urllib.error, urllib.parse, urllib.request, uuid
from pathlib import Path
import xml.etree.ElementTree as ET

ROBOT=os.environ.get('BIGFISH_WECHAT_WXID','').strip()
FORMAT='native_sns_text_state_v1'

def canonical(payload):
    return json.dumps({'account':payload['expectedAccount'],'audience':payload['audience'],'text':payload['text']},ensure_ascii=False,sort_keys=True,separators=(',',':'))
def payload_hash(payload):return hashlib.sha256(canonical(payload).encode('utf8')).hexdigest()
def validate_payload(payload):
    if not ROBOT:raise ValueError('Set BIGFISH_WECHAT_WXID to the verified account wxid')
    if payload.get('expectedAccount')!=ROBOT:raise ValueError('Only the verified robot account is enabled')
    text=payload.get('text','')
    if not isinstance(text,str) or not 1<=len(text.encode('utf8'))<=2000 or '\0' in text:raise ValueError('Expected 1..2000 UTF-8 text bytes without NUL')
    if payload.get('audience') not in {'only_me','public'}:raise ValueError('Unsupported audience')
    if not re.fullmatch('[a-f0-9]{32}',payload.get('requestId','')):raise ValueError('Invalid requestId')
def base_url(value):
    url=urllib.parse.urlparse(value)
    if url.scheme!='http' or url.hostname not in {'127.0.0.1','localhost','::1'} or url.username or url.password or url.path not in {'','/'} or url.query or url.fragment:
        raise ValueError('Expected loopback HTTP base URL without credentials, path, query or fragment')
    return value.rstrip('/')
def api(base,token,route,body=None):
    data=None if body is None else json.dumps(body,ensure_ascii=False).encode('utf8')
    req=urllib.request.Request(base+route,data=data,headers={'Authorization':'Bearer '+token,'Content-Type':'application/json'})
    try:
        with urllib.request.urlopen(req,timeout=15) as response:return json.load(response)
    except urllib.error.HTTPError as exc:
        try:detail=json.loads(exc.read(65536))
        except Exception:detail={'error':'Endpoint unavailable or incompatible'}
        raise RuntimeError(json.dumps({'http':exc.code,'response':detail},ensure_ascii=False)) from None
def save(path,data,create=False):
    path=Path(path)
    if path.is_symlink():raise ValueError('State file must not be a symbolic link')
    path.parent.mkdir(parents=True,exist_ok=True)
    if create:
        with path.open('x',encoding='utf8') as f:json.dump(data,f,ensure_ascii=False,indent=2);f.flush();os.fsync(f.fileno())
        return
    tmp=path.with_name(path.name+'.'+uuid.uuid4().hex+'.tmp')
    with tmp.open('x',encoding='utf8') as f:json.dump(data,f,ensure_ascii=False,indent=2);f.flush();os.fsync(f.fileno())
    os.replace(tmp,path)
def load(path):
    if Path(path).is_symlink():raise ValueError('State file must not be a symbolic link')
    state=json.loads(Path(path).read_text(encoding='utf-8-sig'))
    if state.get('format')!=FORMAT:raise ValueError('Not a native SNS client state file')
    validate_payload(state['payload']);base_url(state['baseUrl'])
    if state.get('payloadHash')!=payload_hash(state['payload']):raise ValueError('Saved payload changed; stop')
    return state
def check_preview(remote,payload):
    if remote.get('requestId')!=payload['requestId'] or remote.get('payloadHash')!=payload_hash(payload):raise ValueError('Prepared request/hash mismatch')
    p=remote['preview'];root=ET.fromstring(p['xml'])
    checks={'account':p.get('account')==payload['expectedAccount'] and root.findtext('username')==payload['expectedAccount'],
        'text':root.findtext('contentDesc')==payload['text'],
        'private':root.findtext('private')==('1' if payload['audience']=='only_me' else '0'),
        'style':p.get('contentStyle')==2 and root.findtext('./ContentObject/contentStyle')=='2',
        'nativeObjectReady':p.get('nativeObjectReady') is True,
        'origin':p.get('origin')==1,'clientId':bool(remote.get('clientId')) and remote['clientId']==p.get('clientId'),
        'createTime':(root.findtext('createTime') or '').isdigit() and int(root.findtext('createTime'))>0}
    if not all(checks.values()):raise ValueError('Native preview failed: '+','.join(k for k,v in checks.items() if not v))
    return checks
def open_cache(tools_dir):
    sys.path.insert(0,str(Path(tools_dir).resolve()))
    core=importlib.import_module('wechat_sns_core');reader=core.Moments()
    if reader.own!=ROBOT:reader.close();raise ValueError('Selected cache is not the verified robot account')
    return reader
def cache_posts(reader):
    # Own full rows only. Summary/draft tables cannot prove a server SNS ID.
    posts=[]
    for tid,user,content in reader.conn.execute('SELECT tid,user_name,content FROM SnsTimeLine WHERE user_name=? ORDER BY tid DESC LIMIT 10000',(ROBOT,)):
        try:
            if isinstance(content,bytes):content=content.decode('utf8')
            root=ET.fromstring(content)
            # Actual WeChat cache rows wrap TimelineObject in SnsDataItem.
            # Read the single direct timeline; never borrow LocalExtraInfo IDs.
            if root.tag=='SnsDataItem':
                timelines=root.findall('./TimelineObject')
                if len(timelines)!=1:continue
                root=timelines[0]
            elif root.tag!='TimelineObject':continue
            xml_id=root.findtext('id') or ''
            if not xml_id:continue
            server_id=str(int(xml_id)&((1<<64)-1));row_id=str(int(tid)&((1<<64)-1))
            if server_id=='0' or server_id!=row_id or user!=ROBOT or root.findtext('username')!=ROBOT:continue
            style=root.findtext('./ContentObject/contentStyle')
            content_type=root.findtext('./ContentObject/type')
            if style and content_type and style!=content_type:continue
            posts.append({'serverId':server_id,'account':ROBOT,'text':root.findtext('contentDesc') or '',
                'private':root.findtext('private'),'style':style or content_type,
                'created':int(root.findtext('createTime') or 0),'clientId':root.findtext('clientId') or root.findtext('clientid') or ''})
        except (ValueError,ET.ParseError,TypeError):continue
    return posts
def match_receipt(state,posts,current_time=None):
    if not state.get('beforeSubmit') or 'baselineIds' not in state:return {'publicationObserved':False,'reason':'No durable pre-submit cache baseline'}
    now=time.time() if current_time is None else current_time
    baseline=set(state['baselineIds']);payload=state['payload'];client_id=state.get('clientId','')
    matches=[p for p in posts if p['serverId'] not in baseline and p['account']==ROBOT and p['text']==payload['text']
        and p['private']==('1' if payload['audience']=='only_me' else '0') and p['style']=='2'
        and state['beforeSubmit']-120<=p['created']<=now+300
        and (not p['clientId'] or p['clientId']==client_id)]
    if len(matches)!=1:return {'publicationObserved':False,'requestDeliveryConfirmed':False,'reason':'No unique new full-cache receipt','matches':len(matches)}
    linked=bool(client_id and matches[0]['clientId']==client_id)
    return {'publicationObserved':True,'requestDeliveryConfirmed':linked,
        'attribution':'client_id_match' if linked else 'content_and_time_only',
        'scope':'new full SnsTimeLine row with matching explicit server ID/account/text/private/style/time',
        'serverId':matches[0]['serverId'],'clientIdLinkedInXml':linked,
        'account':ROBOT,'created':matches[0]['created'],'audience':payload['audience']}
def fetch_status(state,token):
    return api(state['baseUrl'],token,'/SnsNativeText/'+state['payload']['requestId'])
def check(state,path,token,tools_dir):
    try:remote=fetch_status(state,token)
    except Exception as error:
        if not state.get('submitAttempted'):raise
        remote={'status':'endpoint_unavailable','error':str(error)}
    if remote.get('payloadHash') and remote['payloadHash']!=state['payloadHash']:raise ValueError('Status payload hash mismatch')
    if not state.get('submitAttempted') and remote.get('status')=='prepared':
        state['previewChecks']=check_preview(remote,state['payload']);state['clientId']=remote['clientId'];state['phase']='prepared'
    state['lastRemote']=remote;state['lastChecked']=time.time()
    observed={'publicationObserved':False,'reason':'No submit attempt recorded'}
    native_attempted=remote.get('nativeSendInvoked',remote.get('nativeAttempted'))
    if state.get('submitAttempted') and (native_attempted is not False or remote.get('recovered')):
        reader=open_cache(tools_dir)
        try:observed=match_receipt(state,cache_posts(reader))
        finally:reader.close()
    elif state.get('submitAttempted'):
        observed={'publicationObserved':False,'reason':'Native sender has not reported an invocation; do not resend'}
    state['receipt']=observed
    if observed['publicationObserved']:state['phase']='receipt_observed'
    save(path,state)
    return {'requestId':state['payload']['requestId'],'nativeStatus':remote.get('status'),
        'nativeSendInvoked':remote.get('nativeSendInvoked',remote.get('nativeAttempted')),
        'phase':state['phase'],'receipt':observed,'instruction':'Check this same state; do not automatically resubmit'}
def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__);action=p.add_mutually_exclusive_group(required=True)
    action.add_argument('--prepare',action='store_true');action.add_argument('--submit',action='store_true');action.add_argument('--check',action='store_true')
    p.add_argument('--state',type=Path,required=True);p.add_argument('--base-url')
    text=p.add_mutually_exclusive_group();text.add_argument('--text');text.add_argument('--text-file',type=Path)
    p.add_argument('--audience',choices=['only_me','public'],default='public');p.add_argument('--tools-dir',type=Path,default=Path(os.environ.get('BIGFISH_TOOL_DIR',Path(__file__).parent)))
    p.add_argument('--wait',type=float,default=10);args=p.parse_args(argv)
    if not 0<=args.wait<=30:p.error('--wait must be between 0 and 30 seconds')
    token=os.environ.get('WECHAT_AGENT_TOKEN','')
    if len(token)!=64:p.error('Set WECHAT_AGENT_TOKEN to the existing 64-character agent token; it is never printed or saved')
    path=args.state.absolute()
    try:
        if args.prepare:
            if not args.base_url:p.error('--prepare requires --base-url')
            text_value=args.text_file.read_text(encoding='utf-8-sig') if args.text_file else args.text
            payload={'requestId':uuid.uuid4().hex,'expectedAccount':ROBOT,'text':text_value,'audience':args.audience};validate_payload(payload)
            state={'format':FORMAT,'baseUrl':base_url(args.base_url),'payload':payload,'payloadHash':payload_hash(payload),'phase':'prepare_reserved','submitAttempted':False}
            save(path,state,create=True) # Durable ID exists even if the HTTP response is lost.
            remote=api(state['baseUrl'],token,'/SnsNativeText/prepare',payload)
            deadline=time.monotonic()+args.wait
            while remote.get('status')=='preparing' and time.monotonic()<deadline:
                time.sleep(.25);remote=fetch_status(state,token)
            state['lastRemote']=remote
            if remote.get('status')=='prepared':
                state['previewChecks']=check_preview(remote,payload);state['clientId']=remote['clientId'];state['phase']='prepared'
            else:state['phase']=remote.get('status','prepare_unknown')
            save(path,state)
            print(json.dumps({'phase':state['phase'],'requestId':payload['requestId'],'clientId':state.get('clientId'),
                'text':payload['text'],'audience':payload['audience'],'checks':state.get('previewChecks'),
                'publicationObserved':False,'state':str(path)},ensure_ascii=False,indent=2));return 0 if state['phase']=='prepared' else 2
        if args.text is not None or args.text_file or args.base_url:p.error('Submit/check reads the immutable saved state; do not override content or URL')
        state=load(path)
        if args.submit and not state.get('submitAttempted'):
            if state['phase']!='prepared':raise ValueError('State is not prepared; inspect this request before any new preparation')
            remote=fetch_status(state,token);check_preview(remote,state['payload'])
            if remote.get('status')!='prepared':raise ValueError('Native request is no longer prepared; check only')
            reader=open_cache(args.tools_dir)
            try:baseline=cache_posts(reader)
            finally:reader.close()
            state['baselineIds']=[x['serverId'] for x in baseline];state['beforeSubmit']=time.time();state['submitAttempted']=True;state['phase']='submit_attempted'
            save(path,state) # Reserve BEFORE POST. Timeout/exception never clears this.
            submit={**state['payload'],'payloadHash':state['payloadHash'],'clientId':state['clientId']}
            try:state['lastRemote']=api(state['baseUrl'],token,'/SnsNativeText/submit',submit)
            except Exception as error:
                state['lastError']=str(error);save(path,state);raise
            save(path,state)
        deadline=time.monotonic()+args.wait
        while True:
            result=check(state,path,token,args.tools_dir)
            if result['receipt']['publicationObserved'] or time.monotonic()>=deadline or not state.get('submitAttempted'):break
            time.sleep(1)
        print(json.dumps(result,ensure_ascii=False,indent=2));return 0 if result['receipt'].get('requestDeliveryConfirmed') is True else 2
    except Exception as error:
        # Distinguish a failed read/prepare transport from an unknown submit.
        # This flag is persisted only while the client has never reserved POST /submit.
        if isinstance(error,(RuntimeError,urllib.error.URLError)) and path.exists():
            try:
                failed=load(path)
                if not failed.get('submitAttempted') and failed.get('phase') in {'prepare_reserved','prepared'}:
                    failed['transportFailedBeforeSubmit']=True
                    failed['lastError']=str(error)
                    save(path,failed)
            except Exception:pass
        print(json.dumps({'success':False,'error':str(error),'instruction':'Preserve state and use --check; do not retry POST automatically','state':str(path)},ensure_ascii=False,indent=2));return 1
if __name__=='__main__':raise SystemExit(main())
