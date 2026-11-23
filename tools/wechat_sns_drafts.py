"""Prepare reviewable Moments drafts locally. This module cannot publish."""
from __future__ import annotations
from datetime import datetime
import hashlib
import html
import json
import os
from pathlib import Path
import shutil
import subprocess
import uuid
from zoneinfo import ZoneInfo
from wechat_sns_core import SHANGHAI

DEFAULT_ROOT=Path(os.environ.get('BIGFISH_MOMENTS_DRAFT_DIR',Path.cwd()/'state'/'moments'/'drafts'))
FFMPEG=Path(os.environ.get('BIGFISH_FFMPEG','ffmpeg'))

def digest(path):return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def copy_media(source,destination):
    source=Path(source).resolve(strict=True)
    if not source.is_file():raise ValueError('Draft attachment is not a regular file')
    if source.stat().st_size>100*1024*1024:raise ValueError('Draft attachment exceeds this tool\'s 100 MiB limit')
    shutil.copyfile(source,destination)
    return {'file':destination.name,'source':str(source),'sha256':digest(destination),'bytes':destination.stat().st_size}

def voice_video(audio,cover,output,ffmpeg=FFMPEG):
    """Turn an explicitly supplied voice into a cover video, never a fake voice post."""
    ffmpeg=Path(ffmpeg)
    probe=ffmpeg.with_name('ffprobe.exe' if ffmpeg.suffix=='.exe' else 'ffprobe')
    result=subprocess.run([str(probe),'-v','error','-show_entries','format=duration','-of','json',str(audio)],capture_output=True,timeout=20,check=True)
    duration=float(json.loads(result.stdout)['format']['duration'])
    if not 0<duration<=60:raise ValueError('This draft tool supports voice videos up to 60 seconds; split longer audio explicitly')
    subprocess.run([str(ffmpeg),'-hide_banner','-loglevel','error','-nostdin','-n',
                    '-loop','1','-framerate','15','-i',str(cover),'-i',str(audio),
                    '-map','0:v:0','-map','1:a:0','-vf',
                    'scale=720:720:force_original_aspect_ratio=decrease,pad=720:720:(ow-iw)/2:(oh-ih)/2:color=0x0c1422,setsar=1',
                    '-c:v','libx264','-preset','fast','-tune','stillimage','-crf','18','-pix_fmt','yuv420p',
                    '-c:a','aac','-b:a','192k','-ar','48000','-t',str(duration),'-movflags','+faststart',str(output)],
                   capture_output=True,timeout=180,check=True)
    return duration

def make_cover(path):
    from PIL import Image,ImageDraw
    image=Image.new('RGB',(720,720),(12,20,34));draw=ImageDraw.Draw(image)
    for i,height in enumerate((35,55,90,135,78,42,110,165,112,58,38,80,126,76,48)):
        x=150+i*28;draw.rounded_rectangle((x,350-height//2,x+10,350+height//2),radius=5,fill=(144,204,235))
    draw.text((287,520),'VOICE NOTE',fill=(220,237,249))
    image.save(path,'PNG')

def prepare(text='',images=(),voice=None,cover=None,root=DEFAULT_ROOT,ffmpeg=FFMPEG):
    if not isinstance(text,str) or len(text)>10000:raise ValueError('Draft text exceeds this tool\'s 10000-character limit')
    if not text.strip() and not images and not voice:raise ValueError('Draft needs text, images or audio')
    if voice and images:raise ValueError('Choose an image post or a voice-cover video, not both')
    if len(images)>9:raise ValueError('This image-draft tool supports up to nine images')
    if cover and not voice:raise ValueError('--cover requires --voice')
    for image in images:
        from PIL import Image
        with Image.open(image) as im:
            if im.format not in ('PNG','JPEG','BMP'):raise ValueError('Use PNG, JPEG or BMP for this verified WeChat picker')
            im.verify()
    root=Path(root);root.mkdir(parents=True,exist_ok=True)
    draft_id=datetime.now(SHANGHAI).strftime('%Y%m%d-%H%M%S')+'-'+uuid.uuid4().hex[:8]
    destination=root/draft_id;destination.mkdir()
    try:
        media=[];kind='text'
        for n,source in enumerate(images,1):
            path=destination/(str(n)+Path(source).suffix.lower());media.append(copy_media(source,path));kind='images'
        if voice:
            source=Path(voice).resolve(strict=True)
            original=destination/('source'+source.suffix.lower());source_info=copy_media(source,original)
            cover_path=destination/'cover.png'
            if cover:
                from PIL import Image
                with Image.open(cover) as im:im.convert('RGB').save(cover_path,'PNG')
            else:make_cover(cover_path)
            video=destination/'voice-video.mp4';duration=voice_video(original,cover_path,video,ffmpeg)
            media=[{'file':video.name,'sha256':digest(video),'bytes':video.stat().st_size,'duration_seconds':duration,'source_audio':source_info}]
            kind='voice_video'
        draft={'version':1,'id':draft_id,'created_at':datetime.now(SHANGHAI).isoformat(),
               'state':'local_draft','published':False,'kind':kind,'text':text,'media':media,
               'text_sha256':hashlib.sha256(text.encode('utf8')).hexdigest(),
               'requires': ['Review exact account, text, media, audience and location in WeChat before publishing'],
               'transport':'wechat_client_ui','native_publish_api_verified':False}
        (destination/'draft.json').write_text(json.dumps(draft,ensure_ascii=False,indent=2),encoding='utf8')
        (destination/'text.txt').write_text(text,encoding='utf8')
        body=''
        for item in media:
            filename=html.escape(item['file'],quote=True)
            body+=f'<video controls src="{filename}"></video>' if kind=='voice_video' else f'<img src="{filename}" alt="draft attachment">'
        title='朋友圈本地草稿 · 未发布'
        page=f'''<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>{title}</title>
<style>body{{background:#0c1422;color:#e4edf7;font:16px/1.7 system-ui;max-width:760px;margin:40px auto;padding:0 24px}}.badge{{color:#9bd4ed}}article{{background:#162333;border-radius:18px;padding:28px}}pre{{white-space:pre-wrap;font:inherit}}img,video{{max-width:100%;max-height:540px;border-radius:12px}}.media{{display:grid;gap:12px}}small{{color:#adbed1}}</style>
<p class="badge">{title}</p><article><pre>{html.escape(text)}</pre><div class="media">{body}</div></article><p><small>此页只保存在本机。账号、谁可见、提醒谁和位置以微信编辑器中的实际选择为准。本页没有发布按钮，不会上传或发布。</small></p></html>'''
        (destination/'preview.html').write_text(page,encoding='utf8')
        return {'success':True,'draft_id':draft_id,'directory':str(destination.resolve()),'preview':str((destination/'preview.html').resolve()),**draft}
    except Exception:
        # Only this freshly created, uniquely named draft directory is removed.
        if destination.parent.resolve()!=root.resolve():raise
        shutil.rmtree(destination)
        raise

def load(draft_id,root=DEFAULT_ROOT):
    if not draft_id or any(c not in '0123456789-abcdef' for c in draft_id):raise ValueError('Invalid draft identifier')
    directory=Path(root)/draft_id
    draft=json.loads((directory/'draft.json').read_text(encoding='utf8'))
    if (directory/'text.txt').read_text(encoding='utf8')!=draft['text']:
        raise ValueError('Draft text changed; create or review a new draft before publishing')
    for entry in draft['media']:
        if Path(entry['file']).name!=entry['file'] or digest(directory/entry['file'])!=entry['sha256']:
            raise ValueError('Draft attachment changed; create a new draft before publishing')
    return {'success':True,'directory':str(directory.resolve()),**draft}
