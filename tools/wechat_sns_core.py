"""Read the selected account's Moments cache; never modify a WeChat database."""
from __future__ import annotations
import base64
import ctypes
import hashlib
import html
import importlib
import json
import os
import re
from pathlib import Path
import sys
import time
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET
from datetime import datetime,timezone,timedelta
from zoneinfo import ZoneInfo
try:SHANGHAI=ZoneInfo('Asia/Shanghai')
except KeyError:SHANGHAI=timezone(timedelta(hours=8),'Asia/Shanghai')

WORKSPACE = Path(os.environ.get('WECHATAGENT_ROOT',Path.cwd())).resolve()

def identifier(value):
    text = str(value or '')
    try:
        return str(int(text) & ((1 << 64) - 1))
    except ValueError:
        return text

def parse_content(value):
    """Extract the actual media list, full text and stable post identity."""
    value = value.decode('utf-8', errors='replace') if isinstance(value, bytes) else str(value or '')
    result = {'id':'','username':'','create_time':0,'content':'','media':[], 'media_count':0}
    if not value:
        return result
    if '<!DOCTYPE' in value.upper() or '<!ENTITY' in value.upper():
        raise ValueError('Unsupported XML declaration')
    if not value.lstrip().startswith('<'):
        result['content'] = value
        return result
    try:
        root = ET.fromstring(value)
    except ET.ParseError:
        # A damaged cache row is not permission to invent the missing post.
        result['parse_error'] = 'incomplete_xml'
        return result
    timeline = root if root.tag == 'TimelineObject' else root.find('.//TimelineObject')
    if timeline is None:
        timeline = root
    def text(node, name):
        return node.findtext(name, default='') or ''
    result['id'] = identifier(text(timeline,'id'))
    result['username'] = text(timeline,'username')
    try: result['create_time'] = int(text(timeline,'createTime') or 0)
    except ValueError: pass
    result['content'] = text(timeline,'contentDesc')
    content = timeline.find('ContentObject')
    if content is not None:
        result['title'] = text(content,'title')
        result['link'] = text(content,'contentUrl')
        result['content_type'] = text(content,'type')
        for entry in content.findall('./mediaList/media'):
            size = entry.find('size')
            media = {'id':text(entry,'id'),'type':text(entry,'type'),
                     'url':text(entry,'url'),'thumbnail_url':text(entry,'thumb'),
                     'width':0,'height':0}
            for tag,prefix in (('url',''),('thumb','thumbnail_')):
                node=entry.find(tag)
                if node is not None:
                    for attribute in ('key','token','enc_idx'):
                        media[prefix+attribute]=node.get(attribute,'') or text(entry,attribute)
            if size is not None:
                for name in ('width','height'):
                    try: media[name] = int(float(size.get(name,'0')))
                    except ValueError: pass
            result['media'].append(media)
        if not result['content']:
            result['content'] = result.get('title','')
    result['media_count'] = len(result['media'])
    return result

def local_value(value):
    if not isinstance(value,str): raise ValueError('Invalid local account setting')
    if value.startswith('safe:'): raise ValueError('Account settings require the original credential provider')
    if not value.startswith('userdpapi:'): return value
    from ctypes import wintypes
    class Blob(ctypes.Structure):
        _fields_ = [('cbData',wintypes.DWORD),('pbData',ctypes.POINTER(ctypes.c_ubyte))]
    raw=base64.b64decode(value.split(':',1)[1]); buffer=(ctypes.c_ubyte*len(raw)).from_buffer_copy(raw)
    source,output=Blob(len(raw),buffer),Blob()
    crypt=ctypes.WinDLL('crypt32',use_last_error=True);kernel=ctypes.WinDLL('kernel32',use_last_error=True)
    crypt.CryptUnprotectData.argtypes=[ctypes.POINTER(Blob),ctypes.c_void_p,ctypes.c_void_p,ctypes.c_void_p,ctypes.c_void_p,wintypes.DWORD,ctypes.POINTER(Blob)]
    crypt.CryptUnprotectData.restype=wintypes.BOOL;kernel.LocalFree.argtypes=[ctypes.c_void_p]
    if not crypt.CryptUnprotectData(ctypes.byref(source),None,None,None,None,1,ctypes.byref(output)):
        raise ValueError('Current-user credential could not be opened')
    try: return ctypes.string_at(output.pbData,output.cbData).decode('utf8')
    finally: kernel.LocalFree(output.pbData)

def parse_cached_comments(value,post_id,post_owner):
    """Read explicit SNS XML comment/ref IDs, never infer a protobuf schema."""
    raw=value.decode('utf8',errors='replace') if isinstance(value,bytes) else str(value or '')
    if '<!DOCTYPE' in raw.upper() or '<!ENTITY' in raw.upper():raise ValueError('Unsupported XML declaration')
    try:root=ET.fromstring(raw)
    except ET.ParseError:return []
    if root.tag!='SnsDataItem':return []
    timeline=root.find('./TimelineObject')
    if timeline is None or identifier(timeline.findtext('id'))!=identifier(post_id) or timeline.findtext('username')!=post_owner:return []
    entries=root.findall('./LocalExtraInfo/comment_user_list/user_comment')
    def number(node,key):
        try:return int(node.findtext(key) or 0)
        except ValueError:return 0
    def stable(node,wide,narrow):
        return identifier(number(node,wide) or number(node,narrow))
    authors={stable(c,'comment_64id','comment_id'):c.findtext('username') or '' for c in entries}
    result=[]
    for node in entries:
        cid=stable(node,'comment_64id','comment_id')
        if cid=='0':continue
        parent=stable(node,'ref_comment_64id','ref_comment_id')
        parent=None if parent=='0' else parent
        images=number(node,'comment_imageinfo_count');emojis=number(node,'comment_emojiinfo_count')
        result.append({'post_id':identifier(post_id),'comment_id':cid,'type':2,
          'native_type':number(node,'type'),'from_username':node.findtext('username') or '',
          'from_name':node.findtext('nickname') or '',
          'to_username':authors.get(parent,'') if parent else post_owner,'to_name':'',
          'content':node.findtext('content') or '', 'create_time':number(node,'create_time'),
          'deleted':number(node,'b_deleted')!=0,'parent_comment_id':parent,
          'relation_quality':'xml_ref_verified' if parent in authors else 'xml_ref_id_only' if parent else 'xml_root_verified',
          'reference_present':bool(parent),'comment_content_type':number(node,'comment_content_type'),
          'image_count':images,'emoji_count':emojis,'media_unread':bool(images or emojis),
          'content_kind':'mixed' if (images or emojis) and node.findtext('content') else 'image' if images else 'emoji_media' if emojis else 'text',
          'source':'sns_timeline_xml'})
    return result

class Moments:
    def __init__(self, workspace=WORKSPACE):
        self.workspace=Path(workspace)
        config=json.loads((self.workspace/'state/weflow/WeFlow-config.json').read_text(encoding='utf-8-sig'))
        selected=local_value(config['myWxid']);base=Path(local_value(config['dbPath']))
        self.account=base if (base/'db_storage').is_dir() else base/selected
        self.passphrase=local_value(config['decryptKey'])
        sys.path.insert(0,str(self.workspace/'components/weflow-cli/scripts'))
        self.nt=importlib.import_module('nt_decrypt')
        io=json.loads((self.workspace/'state/wechat-io-config.json').read_text(encoding='utf-8-sig'))
        self.own=io.get('self_wxid') or selected.rsplit('_',1)[0]
        self.conn=self.open_database(self.account/'db_storage/sns/sns.db')
    def open_database(self,path):
        if not path.is_file(): raise ValueError('Selected account Moments cache is unavailable')
        if self.nt.verify_passphrase_native(self.passphrase,str(path)) is not True:
            raise ValueError('Selected account database credential did not verify')
        salt=path.open('rb').read(16)
        key=hashlib.pbkdf2_hmac('sha512',bytes.fromhex(self.passphrase),salt,256000,32).hex()
        conn=self.nt.require_sqlcipher().connect(path.resolve().as_uri()+'?mode=ro',uri=True)
        try:
            conn.execute('PRAGMA key = "x\''+key+salt.hex()+'\'"')
            conn.execute('PRAGMA query_only=ON')
            conn.execute('PRAGMA busy_timeout=3000')
            conn.execute('SELECT count(*) FROM sqlite_master').fetchone()
            return conn
        except Exception:
            conn.close();raise ValueError('Selected account cache could not be opened read-only') from None
    def close(self): self.conn.close()
    def names(self,authors):
        if not authors:return {}
        conn=None
        try:
            conn=self.open_database(self.account/'db_storage/contact/contact.db')
            q=','.join('?' for _ in authors)
            rows=conn.execute("SELECT username,COALESCE(NULLIF(remark,''),NULLIF(nick_name,''),NULLIF(alias,''),username) FROM contact WHERE username IN ("+q+')',list(authors)).fetchall()
            return dict(rows)
        except ValueError:return {}
        finally:
            if conn is not None:conn.close()
    def posts(self,limit=20,offset=0,keyword=None,author=None,start=None,end=None,mine=False):
        tables={r[0] for r in self.conn.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        merged={}; counts={}
        if 'SnsTopItem_1' in tables:
            counts['summary_rows']=self.conn.execute('SELECT count(*) FROM SnsTopItem_1').fetchone()[0]
            for tid,user,summary,created in self.conn.execute('SELECT tid,username,summary,create_time FROM SnsTopItem_1 ORDER BY create_time DESC LIMIT 5000'):
                item=parse_content(summary)
                item.update(id=identifier(tid),username=user or item['username'],create_time=int(created or item['create_time']),source_quality='summary')
                merged[item['id']]=item
        if 'SnsTimeLine' in tables:
            counts['full_rows']=self.conn.execute('SELECT count(*) FROM SnsTimeLine').fetchone()[0]
            for tid,user,content in self.conn.execute('SELECT tid,user_name,content FROM SnsTimeLine ORDER BY tid DESC LIMIT 5000'):
                item=parse_content(content);key=identifier(tid)
                item['id']=item['id'] or key
                item['username']=item['username'] or user or ''
                item['source_quality']='incomplete' if item.get('parse_error') else 'full'
                merged.pop(key,None);merged[item['id']]=item
        names=self.names({p['username'] for p in merged.values() if p['username']})
        posts=[]
        for item in merged.values():
            item['display_name']=names.get(item['username'],item['username'])
            if mine and item['username']!=self.own:continue
            if author and author.casefold() not in (item['username']+' '+item['display_name']).casefold():continue
            if keyword and keyword.casefold() not in (item['content']+' '+item.get('title','')).casefold():continue
            if start is not None and item['create_time']<start:continue
            if end is not None and item['create_time']>end:continue
            item['local_time']=datetime.fromtimestamp(item['create_time'],SHANGHAI).strftime('%Y-%m-%d %H:%M:%S') if item['create_time'] else None
            posts.append(item)
        posts.sort(key=lambda p:(p['create_time'],int(p['id']) if p['id'].isdigit() else 0),reverse=True)
        return {'success':True,'source':'local_wechat_cache','complete_feed':False,'cached_rows':counts,
                'total_matching_cached':len(posts),'offset':offset,'has_more':len(posts)>offset+limit,
                'posts':posts[offset:offset+limit], 'note':'Summary rows may omit text/media. Open or refresh Moments in WeChat to update its cache.'}
    def detail(self,post_id,include_deleted=False,cached_post=None):
        item=cached_post
        if item is None:
            result=self.posts(limit=10000)
            item=next((p for p in result['posts'] if p['id']==identifier(post_id)),None)
        if not item: raise ValueError('Post is not present in the selected account cache')
        item=dict(item);events=[]
        tables={r[0] for r in self.conn.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        if 'SnsMessage_tmp3' in tables:
            # Preserve unknown event types; absence of text is not proof of a like.
            post_key=identifier(post_id)
            signed_key=str(int(post_key)-(1<<64)) if post_key.isdigit() and int(post_key)>=1<<63 else post_key
            columns={r[1] for r in self.conn.execute('PRAGMA table_info(SnsMessage_tmp3)')}
            extras=[name for name in ('comment64_id','client_id','serialized_ref_buf') if name in columns]
            for row in self.conn.execute('SELECT create_time,type,feed_id,from_username,from_nickname,to_username,to_nickname,content,del_status,comment_id'+(' ,'+','.join(extras) if extras else '')+' FROM SnsMessage_tmp3 WHERE CAST(feed_id AS TEXT)=? OR CAST(feed_id AS TEXT)=? ORDER BY create_time',
                    (post_key,signed_key)):
                if row[8] and not include_deleted:continue
                event=dict(zip(('create_time','type','post_id','from_username','from_name','to_username','to_name','content','deleted','comment_id',*extras),row))
                stable=event.pop('comment64_id',None)
                event['comment_id']=identifier(stable if stable not in (None,0,'0','') else event['comment_id'])
                event['post_id']=identifier(event['post_id'])
                event['client_id']=str(event.get('client_id') or '')
                ref=event.pop('serialized_ref_buf',None)
                # The protobuf reference schema is unverified. Do not guess a
                # parent comment from arbitrary numeric fields or target names.
                event['parent_comment_id']=None
                event['relation_quality']='target_username_only' if event['to_username'] else 'root_or_unknown'
                event['reference_present']=bool(ref)
                events.append(event)
        if 'SnsTimeLine' in tables:
            post_key=identifier(post_id)
            signed_key=str(int(post_key)-(1<<64)) if post_key.isdigit() and int(post_key)>=1<<63 else post_key
            row=self.conn.execute('SELECT content FROM SnsTimeLine WHERE CAST(tid AS TEXT)=? OR CAST(tid AS TEXT)=? LIMIT 1',(post_key,signed_key)).fetchone()
            if row:
                cached=parse_cached_comments(row[0],post_key,item.get('username') or self.own)
                merged={str(e['comment_id']):e for e in events}
                for event in cached:
                    if event['deleted'] and not include_deleted:
                        merged.pop(event['comment_id'],None);continue
                    merged[event['comment_id']]={**merged.get(event['comment_id'],{}),**event}
                events=sorted(merged.values(),key=lambda e:(e['create_time'],e['comment_id']))
        return {'success':True,'source':'local_wechat_cache','post':item,'cached_interactions':events,'interactions_complete':False}

    def comments_snapshot(self):
        posts=self.posts(limit=500,mine=True)['posts']
        return {'success':True,'source':'local_wechat_cache','own_wxid':self.own,
                'account_directory':self.account.name if hasattr(self,'account') else '',
                'complete_feed':False,'live_refresh':False,'observed_at':int(time.time()),
                'posts':[{**p,'interactions':self.detail(p['id'],include_deleted=True,cached_post=p)['cached_interactions']} for p in posts],
                'capabilities':{'cached_comment_read':True,'stable_comment_id':'when_nonzero_id_cached',
                    'reply_target_username':True,'parent_comment_id_verified':'when_present_in_timeline_xml',
                    'targeted_reply_transport_verified':False,'send_confirmation_verified':False}}

def download_image(media,output,thumbnail=False):
    """Explicit CDN fetch only; no automatic thumbnail downgrade or decryption guess."""
    url=media.get('thumbnail_url' if thumbnail else 'url','')
    def checked(value):
        p=urllib.parse.urlsplit(value)
        if p.scheme not in ('http','https') or not (p.hostname or '').lower().endswith('.qpic.cn') or p.username or p.password or p.port not in (None,443):
            raise ValueError('Media is not on the supported WeChat image CDN')
        return urllib.parse.urlunsplit(('https',p.netloc,p.path,p.query,''))
    url=checked(url)
    prefix='thumbnail_' if thumbnail else ''
    token=media.get(prefix+'token','')
    if token and 'token' not in urllib.parse.parse_qs(urllib.parse.urlsplit(url).query):
        url+=('&' if '?' in url else '?')+'token='+urllib.parse.quote(token,safe='%')+'&idx=1'
    class Redirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self,req,fp,code,msg,headers,newurl):
            return super().redirect_request(req,fp,code,msg,headers,checked(newurl))
    request=urllib.request.Request(url,headers={'User-Agent':'MicroMessenger Client','Accept':'*/*','Accept-Encoding':'identity'})
    with urllib.request.build_opener(Redirect).open(request,timeout=20) as response:
        raw=response.read(25*1024*1024+1)
    if len(raw)>25*1024*1024:raise ValueError('Image exceeds this tool\'s 25 MiB limit')
    from wechat_sns_media import decode_image
    raw=decode_image(raw,media.get(prefix+'key',''))
    import io
    from PIL import Image
    try:
        with Image.open(io.BytesIO(raw)) as im:width,height=im.size;im.verify()
    except Exception:raise ValueError('CDN did not return a decodable image; use the WeChat viewer. No thumbnail substitution was made.') from None
    output=Path(output)
    output.parent.mkdir(parents=True,exist_ok=True)
    with output.open('xb') as stream:stream.write(raw)
    return {'success':True,'path':str(output.resolve()),'width':width,'height':height,'bytes':len(raw),
            'sha256':hashlib.sha256(raw).hexdigest(),'source_quality':'thumbnail' if thumbnail else 'original_url','reencoded':False}
