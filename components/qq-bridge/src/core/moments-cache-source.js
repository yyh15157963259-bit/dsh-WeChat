import { execFile } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

export class MomentsCacheSource {
  constructor({
    python = process.env.BIGFISH_PYTHON || 'python',
    tool = process.env.BIGFISH_SNS_TOOL || path.join(process.cwd(), 'tools', 'wechat-sns.py'),
    root = process.env.WECHATAGENT_ROOT || process.cwd(),
  } = {}) {
    this.python = python; this.tool = tool; this.root = root;
    this.capabilities = { cachedRead: true, liveRefresh: false, verified: false, targetedReply: false, confirmation: false, scope: 'comment_write_transport_only; existing_SNS_publication_unchanged' };
  }
  async verifyIdentity(snapshot) {
    const read = file => JSON.parse(fs.readFileSync(this.root + file,'utf8').replace(/^\uFEFF/,''));
    const io=read('/state/wechat-io-config.json'), project=read('/config/wechatagent.json');
    const get=async(base,route,token)=>{
      const url=new URL(base);
      if(url.protocol!=='http:' || url.hostname!=='127.0.0.1' || url.username || url.password || !['','/'].includes(url.pathname) || url.search || url.hash)throw Error('MOMENTS_IDENTITY_ENDPOINT_INVALID');
      const response=await fetch(url.origin+route,{headers:{Authorization:'Bearer '+token},signal:AbortSignal.timeout(5000)});
      if(!response.ok)throw Error('MOMENTS_LIVE_IDENTITY_UNAVAILABLE');
      return response.json();
    };
    const reader=await get(io.reader_base_url,'/api/v1/reader/status',io.reader_token);
    const hook=await get(project.hook.baseUrl,'/WeChatAgent/health',fs.readFileSync(this.root+'/state/hook/native-token.txt','utf8').trim());
    if(reader.backend!=='weflow-cli-nt' || reader.ownWxid!==snapshot.own_wxid || reader.accountDirectory!==snapshot.account_directory ||
      hook.integration!=='WeChatAgent-1' || hook.version!=='4.1.10.27' || !Array.isArray(hook.databaseAccounts) || hook.databaseAccounts.length!==1 || hook.databaseAccounts[0]!==String(reader.accountDirectory).toLowerCase())throw Error('MOMENTS_LIVE_ACCOUNT_MISMATCH');
    return true;
  }
  snapshot() {
    return new Promise((resolve, reject) => {
      execFile(this.python, [this.tool, '--comments-snapshot', '--json'], {
        windowsHide: true, timeout: 45000, maxBuffer: 8 * 1024 * 1024, encoding: 'utf8',
        env: { ...process.env, PYTHONIOENCODING: 'utf-8' },
      }, async (error, stdout) => {
        if (error) return reject(new Error('MOMENTS_CACHE_READ_FAILED'));
        try {
          const value = JSON.parse(stdout);
          if (!value.success || value.source !== 'local_wechat_cache') throw new Error();
          await this.verifyIdentity(value);
          value.live_identity_verified=true;
          resolve(value);
        } catch(error) { reject(new Error(error.message?.startsWith('MOMENTS_')?error.message:'MOMENTS_CACHE_RESPONSE_INVALID')); }
      });
    });
  }
}
