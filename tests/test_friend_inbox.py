import ast
import importlib.util
import pathlib
import sqlite3
import unittest
import threading
import time
from collections import OrderedDict

ROOT=pathlib.Path(__file__).resolve().parent.parent/'scripts'
spec=importlib.util.spec_from_file_location('inbox',ROOT/'wechat_friend_inbox.py')
inbox=importlib.util.module_from_spec(spec);spec.loader.exec_module(inbox)

class InboxTests(unittest.TestCase):
    def make(self, contacts, rows):
        class Fake(inbox.FriendInbox):
            def connect(self, relative):
                conn=sqlite3.connect(':memory:')
                conn.execute('CREATE TABLE contact(username TEXT,local_type INT,flag INT,delete_flag INT)')
                conn.executemany('INSERT INTO contact VALUES(?,?,?,?)',contacts)
                return conn
            def rows(self,since):return [(r[0],'v3_'+('z'*24),*r[1:]) for r in rows]
        return Fake(None,'.','own','')
    def test_existing_friends_excluded(self):
        reader=self.make([('already',1,3,0)],[('already','v4_'+('x'*20),14,101),('new','v4_'+('y'*20),14,102)])
        self.assertEqual([r['username'] for r in reader.scan(100)],['new'])
        self.assertTrue(reader.scan(100)[0]['verifyUsername'].startswith('v3_'))
    def test_old_latest_sender_metadata_does_not_create_second_request(self):
        reader=self.make([],[('new','v4_'+('x'*20),14,102),('new','v4_'+('y'*20),14,101)])
        self.assertEqual(len(reader.scan(100)),1)
    def test_stranger_cache_is_not_friend_proof(self):
        self.assertFalse(inbox.normal_friend([0,0,0]));self.assertFalse(inbox.normal_friend([1,3,1]))
        self.assertTrue(inbox.normal_friend([1,3,0]))
    def test_actual_verification_shape_keeps_v3_suffix_separate_from_plain_contact_name(self):
        reader=self.make([],[]);verify='v3_'+('a'*198)+'@stranger';ticket='v4_'+('b'*347)
        reader.rows=lambda since:[('new',verify,ticket,30,101)]
        row=reader.scan(100)[0];self.assertEqual(row['username'],'new');self.assertEqual(row['verifyUsername'],verify);self.assertEqual(row['ticket'],ticket)
        reader.rows=lambda since:[('new',verify.replace('@stranger','@chatroom'),ticket,30,101)]
        self.assertEqual(reader.scan(100),[])
    def test_group_and_before_enable_are_excluded(self):
        reader=self.make([],[('a@chatroom','v4_'+('x'*20),14,101),('old','v4_'+('x'*20),14,99)])
        self.assertEqual(reader.scan(100),[])
    def test_readonly_contact_proof_is_bound_to_original_request(self):
        ticket='v4_'+('x'*20);reader=self.make([('new',1,3,0)],[('new',ticket,14,101)])
        row=reader.scan(100,inbox.request_id('own','new',ticket,14,101))
        self.assertTrue(row['currentFriend']);self.assertNotIn('ticket',row)
    def test_all_mode_packaged_and_live_readers(self):
        for file in [ROOT/'reader-api.py']:
            tree=ast.parse(file.read_text(encoding='utf-8-sig'))
            function=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='whitelist_allows')
            scope={};exec(compile(ast.Module(body=[function],type_ignores=[]),str(file),'exec'),scope)
            allows=scope['whitelist_allows']
            self.assertTrue(allows({'mode':'all','private':[]},'private','12345'))
            self.assertTrue(allows({'mode':'all','groups':[]},'group','12345'))
            self.assertFalse(allows({'mode':'none'},'private','12345'))
            self.assertFalse(allows({'mode':'all'},'private','0'))
            self.assertFalse(allows({'mode':'explicit','private':['123']},'private','12345'))
    def test_new_contact_first_message_is_not_skipped_by_another_chat_watermark(self):
        for file in [ROOT/'reader-api.py']:
            tree=ast.parse(file.read_text(encoding='utf-8-sig'))
            cls=next(n for n in tree.body if isinstance(n,ast.ClassDef) and n.name=='Reader')
            method=next(n for n in cls.body if isinstance(n,ast.FunctionDef) and n.name=='poll')
            scope={'time':time,'PAT_TYPE':(62<<32)|49,'push_payload':lambda talker,message,*_: {'rawid':talker,'type':1},'conversation_id':lambda t,n:t}
            exec(compile(ast.Module(body=[method],type_ignores=[]),str(file),'exec'),scope)
            class Stop:
                iteration=0
                def is_set(self):return self.iteration>=2
                def wait(self,_):self.iteration+=1
            class Reader:
                started_at=100;names_refreshed_at=time.monotonic();own_wxid='own';pushed=0
                stop=Stop();seen=OrderedDict();lock=threading.Lock();clients=[];names={};queries=[]
                def selected_talkers(self):return ['existing'] if self.stop.iteration==0 else ['existing','new']
                def messages(self,talker,limit,from_time):
                    self.queries.append((talker,from_time))
                    stamp=120 if talker=='existing' else 110
                    return [{'createTime':stamp}] if stamp>=from_time else []
            reader=Reader();scope['poll'](reader)
            self.assertEqual(reader.pushed,2);self.assertIn(('new',100),reader.queries);self.assertEqual(reader.last_error,'')
    def test_reply_target_after_first_500_contacts_is_resolved_before_pagination(self):
        for file in [ROOT/'reader-api.py']:
            tree=ast.parse(file.read_text(encoding='utf-8-sig'))
            cls=next(n for n in tree.body if isinstance(n,ast.ClassDef) and n.name=='Reader')
            method=next(n for n in cls.body if isinstance(n,ast.FunctionDef) and n.name=='sessions')
            scope={'conversation_id':lambda t,n:t};exec(compile(ast.Module(body=[method],type_ignores=[]),str(file),'exec'),scope)
            class Reader:
                names={}
                def selected_talkers(self):return [str(i) for i in range(1,602)]
            self.assertEqual(scope['sessions'](Reader(),1,'601','private')[0]['username'],'601')
if __name__=='__main__':unittest.main()
