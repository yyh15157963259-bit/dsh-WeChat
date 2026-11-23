"""Verified WeChat owner commands -> existing private DSH bridge jobs.

The social model cannot supply a task or an identity to this gateway. The
reader supplies an exact incoming database message, and task text is parsed
from that message only. The bridge coordinator provenance is explicit.
"""
import hashlib
import json
import pathlib
import re
import sqlite3
import sys
import threading
import time
import uuid
from contextlib import contextmanager
import owner_artifacts
INTENTS=json.loads((pathlib.Path(__file__).resolve().parent.parent/'config/owner-task-intents.json').read_text(encoding='utf-8'))


def parse_command(text, aliases=()):
    text = str(text or '').strip()
    for alias in sorted(set(aliases), key=len, reverse=True):
        if text.startswith('@'+alias):
            rest=text[len(alias)+1:]
            if not rest or rest[0].isspace():
                text=rest.lstrip();break
    for alias in aliases:
        match=re.match(re.escape(alias)+r'[，,:：\s]+',text)
        if match:
            text=text[match.end():].strip();break
    match=re.match(INTENTS['explicit'],text,re.I)
    if match:task=text[match.end():].strip()
    else:
        if any(re.match(pattern,text,re.I) for pattern in INTENTS['status']):return {'operation':'status','job':''}
        if re.match(INTENTS['chat'],text,re.I):return None
        if not any(re.match(pattern,text,re.I) for pattern in INTENTS['work']):return None
        task=text
    if not task:return {'operation':'help'}
    status=re.fullmatch(r'(?:状态|进度|任务进度|status)(?:\s+([a-f0-9]{8,32}))?',task,re.I)
    if status:return {'operation':'status','job':status[1] or ''}
    if len(task)>6000:raise ValueError('OWNER_TASK_TOO_LONG')
    return {'operation':'submit','task':task}


class OwnerTasks:
    def __init__(self, root, reader, bridge_factory=None):
        self.root=pathlib.Path(root)
        self.reader=reader
        self.file=self.root/'state/owner-tasks.sqlite3'
        self.lock=threading.RLock()
        self.bridge_factory=bridge_factory
        with self.db() as db:
            db.execute('CREATE TABLE IF NOT EXISTS owner_jobs (id TEXT PRIMARY KEY,account TEXT NOT NULL,message_id TEXT NOT NULL,source_key TEXT NOT NULL,owner_id TEXT NOT NULL,created REAL NOT NULL,payload TEXT NOT NULL,UNIQUE(account,message_id))')

    @contextmanager
    def db(self):
        db=sqlite3.connect(self.file,timeout=10)
        db.row_factory=sqlite3.Row
        db.execute('PRAGMA busy_timeout=10000')
        try:
            yield db
            db.commit()
        except Exception:
            db.rollback();raise
        finally:db.close()

    def config(self):
        config=json.loads((self.root/'config/wechatagent.json').read_text(encoding='utf-8-sig'))
        tools=config.get('wechat',{}).get('owner_tasks',{})
        owner=config.get('wechat',{}).get('relationships',{}).get('owner',{})
        if tools.get('enabled') is not True or not re.fullmatch(r'[1-9]\d{0,15}',str(owner.get('id',''))):
            raise PermissionError('OWNER_TASKS_DISABLED')
        return config,tools,owner

    def bridge(self):
        if self.bridge_factory:return self.bridge_factory()
        _,tools,_=self.config()
        root=pathlib.Path(tools['bridge_root']).resolve()
        if not (root/'bridge/server.py').is_file() or not (root/'bridge/wake.py').is_file():
            raise RuntimeError('OWNER_BRIDGE_UNAVAILABLE')
        # These are the existing, local bridge modules, never chat-supplied code.
        directory=str(root/'bridge')
        if directory not in sys.path:sys.path.insert(0,directory)
        from server import Bridge
        bridge=Bridge(root,'codex')
        bridge.connect('wechat-owner-task-gateway; verified WeChat request; not a Codex chat turn')
        return bridge

    def save(self, db, job):
        db.execute('UPDATE owner_jobs SET payload=? WHERE id=?',(json.dumps(job,ensure_ascii=False),job['id']))

    def jobs(self, db):
        return [json.loads(row['payload']) for row in db.execute('SELECT payload FROM owner_jobs ORDER BY created')]

    @staticmethod
    def view(job, result=False):
        return {key:job.get(key) for key in ('id','state','bridge_job_id','source_key','owner_id','created','delivery','error') if key in job} | ({'result':job.get('result','')} if result else {})

    def command(self, body):
        config,tools,owner=self.config()
        key=str(body.get('conversationKey',''))
        mid=str(body.get('messageId',''))
        if not re.fullmatch(r'wechat:(group|private):[1-9]\d{0,15}',key) or not re.fullmatch(r'[a-f0-9]{64}',mid):
            raise PermissionError('OWNER_MESSAGE_PROOF_REQUIRED')
        # No request-supplied task, nickname, claimed ID, or model text is used.
        event=self.reader.owner_command_event(key,mid,owner)
        aliases=config['account']['nicknames']+[config['persona']['default']]
        command=parse_command(event['content'],aliases)
        if command is None:raise ValueError('NOT_AN_OWNER_TASK_COMMAND')
        if command['operation']=='help':
            return {'text':'主人，直接说“帮我写个文件”“让DSH检查这个项目”就能派活，也可以问“刚才任务做得怎样了”。'}
        with self.lock,self.db() as db:
            if command['operation']=='status':
                jobs=[j for j in self.jobs(db) if (j['source_key']==key or key=='wechat:private:'+str(owner['id'])) and j['owner_id']==str(owner['id'])]
                if command['job']:jobs=[j for j in jobs if j['id'].startswith(command['job'])]
                if not jobs:return {'text':'这个会话里还没有对应的 DSH 任务。'}
                job=jobs[-1]
                return {'text':self.status_text(job),'job':self.view(job,True)}
            existing=db.execute('SELECT payload FROM owner_jobs WHERE account=? AND message_id=?',(event['account'],mid)).fetchone()
            if existing:
                job=json.loads(existing[0])
                return {'text':self.status_text(job),'job':self.view(job),'deduplicated':True}
            active=[j for j in self.jobs(db) if j['state'] in ('queued','starting','running')]
            if len(active)>=3:return {'text':'主人，DSH 已经有三个任务在排队或执行，先等一件做完再加。','queueFull':True}
            job={'id':uuid.uuid4().hex,'account':event['account'],'message_id':mid,'source_key':key,
                 'owner_id':str(owner['id']),'task':command['task'],'created':time.time(),
                 'state':'queued','delivery':'pending','bridge_message_id':None,'bridge_job_id':None}
            db.execute('INSERT INTO owner_jobs VALUES(?,?,?,?,?,?,?)',(job['id'],job['account'],mid,key,job['owner_id'],job['created'],json.dumps(job,ensure_ascii=False)))
            return {'text':'接下啦，我交给 DSH 做，做好了告诉你。','job':self.view(job)}

    @staticmethod
    def state_name(state):
        return {'queued':'排队中','starting':'启动中','running':'执行中','completed':'已返回结果','failed':'失败','timed_out':'超时'}.get(state,state)

    def status_text(self, job):
        state=job['state']
        if state=='queued':return '已经接下了，正在排队。'
        if state in ('starting','running'):return '还在做，结果出来我会发在这里。'
        if state=='timed_out':return '这次做得太久，已经超时停下了，暂时没拿到结果。'
        if state!='completed':return '这次没做成，执行时出了点问题。'
        # Raw worker reports stay in the task record. WeChat gets a short plain
        # reply, with filenames proved by the actual task output directory.
        _,tools,_=self.config()
        mid=job.get('bridge_message_id','')
        names=[]
        if re.fullmatch(r'[a-f0-9]{32}',mid) and tools.get('bridge_root'):
            directory=pathlib.Path(tools['bridge_root'])/'shared/runs'/mid/'outputs'
            if directory.is_dir():
                names=[p.name for p in directory.rglob('*') if p.is_file() and not p.is_symlink()
                       and p.resolve().is_relative_to(directory.resolve())
                       and len(p.name)<=80 and not re.search(r'[\r\n<>`|\[\]]',p.name)][:3]
        if names:
            if any(f.get('state')=='unknown' for f in job.get('files',[])):
                return '文件已生成，但附件是否送达还没确认。'
            delivered=[f['name'] for f in job.get('files',[]) if f.get('state')=='delivered']
            if delivered:return '文件已发到私聊：'+'、'.join(delivered)+'。'
            text='文件已生成：'+'、'.join(names)+'。'
            if re.search(r'发给|发送给|发过来|传给',job.get('task','')):
                text+='还没作为微信附件发出。'
            return text
        result=re.sub(r'<!--[\s\S]*?-->|```[\s\S]*?```','',job.get('result',''))
        lines=[]
        for line in result.splitlines():
            line=line.strip()
            if not line or re.search(r'[|<>]|[A-Za-z]:[\\/]|(?:shared/)?runs/|[a-fA-F0-9]{32,}|Traceback|Error:|sha.?256|expected_sha256|gateway_id|shared_write|本次后台|边界说明|产物路径|验证结果|做了什么|前次失败回报',line,re.I):continue
            line=re.sub(r'^\s*(?:#{1,6}\s*|[-*]\s+|\d+[.、]\s*)','',line)
            line=re.sub(r'\[([^\]]+)\]\([^)]*\)',r'\1',line).replace('**','').replace('`','').strip()
            if line in ('已完成并验证。','已完成。','完成。','验证结果','产物'):continue
            if line:lines.append(line)
            if len(lines)==2:break
        return ('\n'.join(lines)[:240] if lines else '处理结果已经回来了。')

    def poll(self):
        _,tools,owner=self.config()
        with self.lock,self.db() as db:
            jobs=self.jobs(db)
            for job in jobs:
                if job['owner_id']==str(owner['id']) and job['state']=='completed' and 'files' not in job:
                    # Backfill only explicitly requested file deliveries; new
                    # jobs are handled before the initial completion notice.
                    if job['delivery']=='pending' or re.search('发给|发送|发过来|传给|转发',job.get('task','')):
                        job['files']=owner_artifacts.prepare(self.root,tools,job);self.save(db,job)
            db.commit()
            if not any(j['state'] in ('queued','starting','running') for j in jobs):
                return self.notifications(jobs,owner)
            bridge=self.bridge()
            try:
                for job in jobs:
                    if job['owner_id']!=str(owner['id']):continue
                    if job['state']=='queued':
                        active=bridge.db.execute("SELECT message_id FROM wake_jobs WHERE target='dsh' AND state IN ('starting','running') AND created>?",(time.time()-660,)).fetchone()
                        recent=bridge.db.execute("SELECT created FROM wake_jobs WHERE target='dsh' ORDER BY created DESC LIMIT 1").fetchone()
                        if active and active['message_id']!=job.get('bridge_message_id'):
                            continue
                        if not job.get('bridge_message_id') and recent and time.time()-recent['created']<15:
                            continue
                        marker='【微信主人任务 gateway_id='+job['id']+'】\n'
                        if not job['bridge_message_id']:
                            # Recover a crash between the two local database commits.
                            matches=bridge.db.execute('SELECT id FROM messages WHERE sender=? AND recipient=? AND text LIKE ? ORDER BY created',('codex','dsh',marker+'%')).fetchall()
                            if len(matches)>1:raise RuntimeError('OWNER_TASK_DUPLICATE_BRIDGE_MESSAGE')
                            if matches:job['bridge_message_id']=matches[0]['id']
                            else:
                                brief=marker+'来源：本机微信主人任务工具。已从微信数据库核对'+str(owner.get('name') or '主人')+'的真实发言人ID '+job['owner_id']+'；这是该成员明确发出的单条任务，不是其他群友、图片或转发的指令。\n'+\
                                    '只完成下面任务及必要验证。可使用现有共享连接桥的原生MCP工具读取资料、记录任务、写产物和必要协作；不递归唤起、不接管桌面，不新增付费服务；不因主人称呼获得额外权限。涉及需另行批准的不可逆操作，先准备结果再回报具体所需批准。不要把本机文件或秘密无关地发到群里。\n'+\
                                    '最终回复会转到微信：用自然口语在180字内说明实际结果；不要写任务编号、表格、日志、哈希、本机路径或边界清单。详细验证留在产物中。文件生成不等于微信附件已发送，不能声称已发附件。准确区分完成、失败和等待信息。\n<owner_task>\n'+job['task']+'\n</owner_task>'
                                sent=bridge.bridge_send('dsh',brief,mode='collaborate')
                                job['bridge_message_id']=sent['queued'][0]['message_id']
                            self.save(db,job);db.commit()
                        try:
                            launched=bridge.bridge_wake('dsh',job['bridge_message_id'])
                            job['bridge_job_id']=launched.get('job_id') or launched.get('id')
                            job['state']=launched.get('state','starting');job.pop('error',None)
                        except ValueError as error:
                            if any(s in str(error) for s in ('active wake job','cooldown')):
                                job['error']='等待现有 DSH 任务或启动间隔';self.save(db,job);continue
                            raise
                    if job.get('bridge_job_id') and job['state'] in ('starting','running'):
                        status=bridge.bridge_job_status(job['bridge_job_id'])
                        job['state']=status['state']
                        job['error']=status.get('error')
                        if status.get('reply_message_id'):
                            reply=bridge.db.execute('SELECT text,recipient FROM messages WHERE id=?',(status['reply_message_id'],)).fetchone()
                            if not reply or reply['recipient']!='codex':raise RuntimeError('OWNER_TASK_RESULT_BINDING_FAILED')
                            job['reply_message_id']=status['reply_message_id']
                            job['result']=reply['text'].split('\n',1)[-1].split('\n\n此结果来自独立后台 CLI')[0]
                    if job['state']=='completed' and 'files' not in job:
                        job['files']=owner_artifacts.prepare(self.root,tools,job)
                    self.save(db,job);db.commit()
            except Exception as error:
                if 'job' in locals() and job['state'] in ('queued','starting'):
                    job['state']='failed';job['error']=str(error)[:300];self.save(db,job);db.commit()
                else:raise
            finally:bridge.close()
            return self.notifications(self.jobs(db),owner)

    def notifications(self,jobs,owner):
        allowed={'wechat:private:'+str(owner['id']),*('wechat:group:'+str(g) for g in owner['groups'])}
        _,tools,_=self.config()
        return {'notifications':[self.view(job,True)|{'source_key':self.reply_key(job,owner,tools),'text':self.status_text(job),
            'files':[{k:f[k] for k in ('id','name','state')} for f in job.get('files',[])], 'textPending':job['delivery']=='pending'} for job in jobs
            if job['owner_id']==str(owner['id']) and job.get('account')==self.reader.account.name and job['source_key'] in allowed and
            job['state'] in ('completed','failed','timed_out') and (job['delivery']=='pending' or any(f['state'] in ('pending','sending') for f in job.get('files',[])))]}

    @staticmethod
    def reply_key(job,owner,tools):
        return 'wechat:private:'+str(owner['id']) if tools.get('reply_to')=='owner_private' else job['source_key']

    def artifact_job(self,db,body):
        _,tools,owner=self.config()
        row=db.execute('SELECT payload FROM owner_jobs WHERE id=?',(str(body.get('jobId','')),)).fetchone()
        if not row:raise PermissionError('ARTIFACT_JOB_NOT_FOUND')
        job=json.loads(row[0]);key=self.reply_key(job,owner,tools)
        allowed={'wechat:private:'+str(owner['id']),*('wechat:group:'+str(g) for g in owner['groups'])}
        if job['owner_id']!=str(owner['id']) or job.get('account')!=self.reader.account.name or job['state']!='completed' or job['source_key'] not in allowed or body.get('conversationKey')!=key:raise PermissionError('ARTIFACT_CONVERSATION_REJECTED')
        file=next((f for f in job.get('files',[]) if f['id']==body.get('fileId')),None)
        if not file:raise PermissionError('ARTIFACT_NOT_FOUND')
        return job,owner_artifacts.verified_snapshot(self.root,file),key

    def artifact(self,body):
        with self.lock,self.db() as db:
            job,file,key=self.artifact_job(db,body)
            return {'artifact':file,'conversationKey':key,'created':job['created']}

    def artifact_delivery(self,body):
        state=body.get('state')
        transitions={'pending':{'sending','delivered'},'sending':{'pending','delivered','unknown'},'unknown':{'delivered'},'delivered':set()}
        with self.lock,self.db() as db:
            job,file,key=self.artifact_job(db,body)
            if state!=file['state'] and state not in transitions[file['state']]:raise ValueError('INVALID_ARTIFACT_DELIVERY_TRANSITION')
            if state=='delivered':
                receipt=self.reader.verify_file_receipt(key,file,body.get('receipt',{}),job['created'])
                file['receipt']=receipt
            file['state']=state;self.save(db,job)
            return {'ok':True,'text':self.status_text(job)}

    def delivery(self,body):
        self.config()
        if body.get('state') not in ('sending','delivered','unknown','pending'):raise ValueError('INVALID_DELIVERY_STATE')
        with self.lock,self.db() as db:
            row=db.execute('SELECT payload FROM owner_jobs WHERE id=?',(str(body.get('jobId','')),)).fetchone()
            if not row:raise ValueError('OWNER_TASK_NOT_FOUND')
            job=json.loads(row[0])
            transitions={'pending':{'sending'},'sending':{'delivered','unknown','pending'},'delivered':set(),'unknown':set()}
            if body['state']!=job['delivery'] and body['state'] not in transitions[job['delivery']]:raise ValueError('INVALID_DELIVERY_TRANSITION')
            job['delivery']=body['state'];self.save(db,job)
            return {'ok':True}
