#!/usr/bin/env python3
"""微信朋友圈：完整缓存读取、搜索、分页、看图和本地图文/语音视频草稿。

This command never publishes, likes or comments. Existing publication is
handled by sns-publish.py through SNS, with its explicit failure fallback.
"""
from datetime import datetime, time as clocktime
import argparse
import json
import os
from pathlib import Path
import sys
from zoneinfo import ZoneInfo
from wechat_sns_core import Moments, download_image, SHANGHAI
from wechat_sns_drafts import prepare, load, DEFAULT_ROOT

def timestamp(value,end=False):
    if value is None:return None
    if value.isdigit():return int(value)
    date=datetime.fromisoformat(value)
    if len(value)==10:date=datetime.combine(date.date(),clocktime.max if end else clocktime.min)
    if date.tzinfo is None:date=date.replace(tzinfo=SHANGHAI)
    return int(date.timestamp())

def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    action=parser.add_mutually_exclusive_group()
    action.add_argument('--list',nargs='?',const=20,default=None,type=int,metavar='N')
    action.add_argument('--stats',action='store_true')
    action.add_argument('--detail',metavar='POST_ID')
    action.add_argument('--download-media',metavar='POST_ID')
    action.add_argument('--capabilities',action='store_true')
    action.add_argument('--comments-snapshot',action='store_true',help='Read own posts and cached comments once; never refresh or send')
    action.add_argument('--draft',action='store_true')
    action.add_argument('--draft-info',metavar='DRAFT_ID')
    action.add_argument('--publish-plan',metavar='DRAFT_ID')
    action.add_argument('--verify-draft',metavar='DRAFT_ID',help='Look for exact own-post cache matches after UI publishing')
    parser.add_argument('--json',action='store_true',help='Full machine-readable output, never truncated')
    parser.add_argument('--offset',type=int,default=0)
    parser.add_argument('--keyword')
    parser.add_argument('--author',help='wxid or cached contact display name')
    parser.add_argument('--mine',action='store_true')
    parser.add_argument('--since',help='YYYY-MM-DD, ISO datetime or Unix seconds; Asia/Shanghai')
    parser.add_argument('--until')
    parser.add_argument('--index',type=int,default=1,help='Media index, starting at 1')
    parser.add_argument('--thumbnail',action='store_true',help='Explicitly request thumbnail instead of original URL')
    parser.add_argument('--output',type=Path)
    text=parser.add_mutually_exclusive_group()
    text.add_argument('--text',default='')
    text.add_argument('--text-file',type=Path)
    parser.add_argument('--image',action='append',type=Path,default=[])
    parser.add_argument('--voice',type=Path,help='Audio to package as a cover video for Moments')
    parser.add_argument('--cover',type=Path)
    parser.add_argument('--draft-root',type=Path,default=DEFAULT_ROOT)
    args=parser.parse_args(argv)
    if not 0<=args.offset<=100000:parser.error('--offset must be between 0 and 100000')
    if args.list is not None and not 1<=args.list<=500:parser.error('--list must be between 1 and 500')
    if args.download_media and (not args.output or args.index<1):parser.error('Media download needs --output and a positive --index')
    if (args.image or args.voice or args.cover or args.text_file or args.text) and not args.draft:
        parser.error('Draft content requires --draft')
    reader=None
    try:
        if args.capabilities:
            result={'success':True,'read':{'full_cached_text':True,'summaries_labeled':True,'search':True,'author_filter':True,'date_filter':True,'pagination':True,'detail':True,'image_cdn_download':True,'live_server_feed':False},
                    'draft':{'text':True,'images':True,'voice_as_cover_video':True,'native_moments_voice_bubble':False},
                    'publication':{'transport':'existing_sns_publisher','entrypoint':os.environ.get('BIGFISH_SNS_PUBLISHER',str(Path(__file__).with_name('sns-publish.py'))),
                      'native_routes':['/SnsNativeText/prepare','/SnsNativeText/submit','/SnsNativeText/{requestId}'],
                      'native_publish_not_retested_this_run':True,'explicit_ui_fallback_on_definite_presubmit_failure':True,'automatic_publish':False},
                    'comments':{'cached_read':True,'live_refresh':False,'reply_target_username':True,'parent_comment_id_verified':'when_present_in_timeline_xml','media_comment_detection':True,'targeted_reply_transport_verified':False,'send_confirmation_verified':False},
                    'chat_voice_sender':str(Path(__file__).with_name('wechat_voice_send.py'))}
        elif args.draft:
            content=args.text_file.read_text(encoding='utf-8-sig') if args.text_file else args.text
            result=prepare(content,args.image,args.voice,args.cover,args.draft_root)
        elif args.draft_info or args.publish_plan or args.verify_draft:
            result=load(args.draft_info or args.publish_plan or args.verify_draft,args.draft_root)
            if args.verify_draft:
                reader=Moments()
                posts=reader.posts(limit=500,mine=True,start=int(datetime.fromisoformat(result['created_at']).timestamp())-2)['posts']
                expected_count=len(result['media'])
                matches=[p for p in posts if p['content']==result['text'] and p['media_count']==expected_count]
                if result['kind']=='voice_video':
                    matches=[p for p in matches if p.get('content_type')=='15' or any(v.get('type')=='6' for v in p['media'])]
                result={'success':True,'state':'single_cache_match' if len(matches)==1 else 'no_cache_match' if not matches else 'ambiguous_cache_matches',
                        'draft_id':result['id'],'matches':[{'post_id':p['id'],'create_time':p['create_time'],'media_count':p['media_count']} for p in matches],
                        'note':'A cache match supports receipt verification; check the actual WeChat post. An absent cache match is not permission to repost.'}
            if args.publish_plan:
                result['ready_for_publication']=False
                result['ui_steps']=['Verify the currently logged-in account and the reviewed draft contents.',
                    'Open WeChat > Discover > Moments. Capture the current UI before every action.',
                    'For image/video posts, use the observed camera button and select only this draft\'s snapshotted attachments. For text-only posts, right-click the camera and choose the observed Publish text menu item.',
                    'Enter text.txt; inspect the actual composer, attachment count/order, audience and location.',
                    'Submit only when the exact content and destination are authorized by the user; never use a test post.',
                    'Verify the new post and its content/media after submission; an empty draft or click is not a publishing receipt.']
        else:
            reader=Moments()
            if args.comments_snapshot:
                result=reader.comments_snapshot()
            elif args.stats:
                data=reader.posts(limit=10000)
                result={'success':True,'source':data['source'],'complete_feed':False,'data':{
                    'cachedPosts':len(data['posts']),'fullPosts':sum(p['source_quality']=='full' for p in data['posts']),
                    'summaryOnlyPosts':sum(p['source_quality']=='summary' for p in data['posts']),
                    'cachedAuthors':len({p['username'] for p in data['posts']}),
                    'myCachedPosts':sum(p['username']==reader.own for p in data['posts'])},'cached_rows':data['cached_rows']}
            elif args.detail or args.download_media:
                result=reader.detail(args.detail or args.download_media)
                if args.download_media:
                    media=result['post']['media']
                    if args.index>len(media):raise ValueError('Media is not in the full cached post; open that post in WeChat first')
                    result=download_image(media[args.index-1],args.output,args.thumbnail)
            else:
                start,end=timestamp(args.since),timestamp(args.until,True)
                if start is not None and end is not None and start>end:raise ValueError('--since is later than --until')
                result=reader.posts(args.list or 20,args.offset,args.keyword,args.author,start,end,args.mine)
        if args.json or 'posts' not in result:
            print(json.dumps(result,ensure_ascii=False,indent=2))
        else:
            print('本地缓存快照；不代表完整或刚刷新的朋友圈。')
            for post in result['posts']:
                status='完整缓存' if post['source_quality']=='full' else '仅摘要/待在微信打开'
                print(f"{post['local_time'] or '时间未缓存'} | {post['display_name']} | {status} | 图片/媒体 {post['media_count']} | ID {post['id']}")
                print(post['content'] or '（正文未缓存）')
                print()
        return 0
    except (ValueError,KeyError,FileNotFoundError) as error:
        print(json.dumps({'success':False,'error':str(error)},ensure_ascii=False),file=sys.stderr);return 1
    except Exception as error:
        print(json.dumps({'success':False,'error':'Moments operation failed','type':type(error).__name__}),file=sys.stderr);return 1
    finally:
        if reader is not None:reader.close()

if __name__=='__main__':raise SystemExit(main())
