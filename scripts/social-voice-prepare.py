"""Prepare speech for the social bridge. No WeChat submission capability."""
import json
import os
from pathlib import Path
import re
import sys
import urllib.request
import uuid

def speech_timing(text):
    # Keep the same reference voice. Use the written phrasing to set pace and
    # the pause between generated chunks, without changing the spoken words.
    if re.search(r'…|\.{3,}|——',text):
        return {'speed_factor':0.94,'fragment_interval':0.36}
    if re.search(r'[!！][”」』]*$',text):
        return {'speed_factor':1.07,'fragment_interval':0.22}
    phrases=[part for part in re.split(r'[。！？!?，、,；;\n]+',text) if part.strip()]
    if len(phrases)>1:
        return {'speed_factor':0.98,'fragment_interval':0.27}
    return {'speed_factor':1.0,'fragment_interval':0.30}

def main():
    text=sys.stdin.read().strip()
    if not 1<=len(text)<=120:raise ValueError('VOICE_TEXT_LENGTH')
    tools_dir=Path(os.environ.get('BIGFISH_TOOL_DIR',Path(__file__).resolve().parents[1]/'tools')).resolve()
    ref_audio=Path(os.environ.get('BIGFISH_VOICE_REF_AUDIO','')).resolve()
    ffmpeg=Path(os.environ.get('BIGFISH_FFMPEG','ffmpeg'))
    voice_deps=Path(os.environ.get('BIGFISH_VOICE_DEPS',''))
    tts_base=os.environ.get('BIGFISH_TTS_BASE','http://127.0.0.1:9880').rstrip('/')
    if not ref_audio.is_file():raise ValueError('Set BIGFISH_VOICE_REF_AUDIO to an existing reference WAV')
    sys.path.insert(0,str(tools_dir))
    from wechat_prepare_voice import prepare
    body={'text':text,'text_lang':'zh','ref_audio_path':str(ref_audio),
          'prompt_text':'','prompt_lang':'zh','text_split_method':'cut5','batch_size':1,'media_type':'wav','streaming_mode':False}
    body.update(speech_timing(text))
    req=urllib.request.Request(tts_base+'/tts',data=json.dumps(body).encode(),headers={'Content-Type':'application/json'})
    with urllib.request.urlopen(req,timeout=100) as response:data=response.read(20*1024*1024)
    folder=Path(__file__).resolve().parents[1]/'state/voices/social'/uuid.uuid4().hex
    folder.mkdir(parents=True)
    source=folder/'speech.wav';source.write_bytes(data)
    manifest=prepare(source,folder/'encoded',ffmpeg,voice_deps)
    if not 200<=manifest['duration_ms']<=60000:raise ValueError('VOICE_DURATION_LIMIT')
    print(json.dumps({'path':str(folder/'encoded/voice.silk'),'duration_ms':manifest['duration_ms']}))

if __name__=='__main__':main()
