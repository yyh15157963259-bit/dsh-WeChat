// Existing social DB + native persona, with own-post read-only cache intake.
import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
const WS = process.env.WECHATAGENT_ROOT || process.cwd();
const argv = process.argv.slice(2), has = name => argv.includes(name);
const arg = (name, fallback = '') => argv.includes(name) ? argv[argv.indexOf(name) + 1] ?? fallback : fallback;
const state = path.resolve(arg('--state', WS + '/state'));
const base = WS + '/components/qq-bridge/src';
const { createSharedMemory } = await import(pathToFileURL(base + '/core/shared-memory.js'));
const { MomentsCommentEngine, momentsSettings } = await import(pathToFileURL(base + '/core/moments-comments.js'));
const { MomentsCacheSource } = await import(pathToFileURL(base + '/core/moments-cache-source.js'));
const { DshPluginClient } = await import(pathToFileURL(base + '/dsh/plugin-client.js'));
const { socialPersona } = await import(pathToFileURL(base + '/core/social-persona.js'));
const configFile = path.join(state, 'moments-comments.json');
const config = () => momentsSettings(fs.existsSync(configFile) ? JSON.parse(fs.readFileSync(configFile, 'utf8')) : {});
function modelEngine(memory, source, settings) {
  const cfg = JSON.parse(fs.readFileSync(path.join(state, 'bridge-config.json'), 'utf8').replace(/^\uFEFF/, ''));
  const token = process.env.SOCIAL_DSH_TOKEN || fs.readFileSync(path.join(state, 'social-dsh-token.txt'), 'utf8').trim();
  const client = new DshPluginClient({ token });
  return new MomentsCommentEngine({ store: memory.moments, source, config: settings,
    generate: (prompt, metadata) => {
      const { conversationKey, ...rest } = metadata;
      const persona = socialPersona(cfg, conversationKey, () => { throw new Error('INLINE_EFFECTIVE_PERSONA_REQUIRED'); });
      return client.followup(conversationKey, prompt, { ...rest, ...persona });
    } });
}
let memory;
try {
  if (has('--help')) {
    console.log('sns-comments.mjs --status | --poll | --run-once | --configure --mode off|draft --author WXID --post POST_ID\n--poll only reads WeChat and persists local baseline/comments; --run-once may call the existing model for a new allowed comment. --draft-existing requires --post, --comment, --author and --authorization-ref for one explicitly authorized historical test comment; it never sends or enables automation. No verified sending API is installed. Old comments are never auto-replied.');
  } else {
    memory = createSharedMemory(state);
    const source = new MomentsCacheSource();
    if (has('--configure')) {
      const mode = arg('--mode', 'off');
      // Live test-mode sending is deliberately not exposed before the native
      // targeted reply + confirmation route has been verified.
      if (!['off', 'draft'].includes(mode)) throw new Error('COMMENT_TRANSPORT_NOT_VERIFIED: only off/draft can be enabled');
      const settings = momentsSettings({ ...config(), mode,
        testAuthors: arg('--author') ? [arg('--author')] : config().testAuthors,
        testPosts: arg('--post') ? [arg('--post')] : config().testPosts });
      if (mode !== 'off' && (!settings.testAuthors.length || !settings.testPosts.length)) throw new Error('EXPLICIT_AUTHOR_AND_POST_REQUIRED');
      const temp = configFile + '.tmp'; fs.writeFileSync(temp, JSON.stringify(settings, null, 2)); fs.renameSync(temp, configFile);
      console.log(JSON.stringify({ saved: true, mode, sends_enabled: false }));
    } else if (has('--poll')) {
      const snapshot = await source.snapshot();
      console.log(JSON.stringify({ ...memory.moments.ingest(snapshot), confirmed: memory.moments.reconcile(snapshot), ...memory.moments.stats(), capabilities: snapshot.capabilities }));
    } else if (has('--draft-existing')) {
      const author=arg('--author'),pid=arg('--post');
      memory.moments.ingest(await source.snapshot());
      const job=memory.moments.authorizeExisting({postId:pid,commentId:arg('--comment'),authorWxid:author,authorizationRef:arg('--authorization-ref'),reconsiderContentRule:has('--reconsider-content-rule')});
      const settings=momentsSettings({...config(),mode:'draft',testAuthors:[author],testPosts:[pid],onlyJobId:job.id});
      const result=job.state==='pending'?await modelEngine(memory,source,()=>settings).tick():{state:job.state,id:job.id,reused:true};
      console.log(JSON.stringify({...result,job:memory.moments.getJob(job.id),reply_sha256:memory.moments.replyHash(job.id),sends_enabled:false}));
    } else if (has('--run-once')) {
      if (config().mode === 'off') throw new Error('MOMENTS_DISABLED');
      console.log(JSON.stringify(await modelEngine(memory,source,config).tick()));
    } else {
      console.log(JSON.stringify({ settings: config(), ...memory.moments.stats(), jobs: memory.moments.jobs(),
        capabilities: source.capabilities, note: 'Cached intake only; targeted comment sending is not verified. Private memory is excluded from public prompts.' }));
    }
  }
} catch (error) { console.error(JSON.stringify({ error: error.message })); process.exitCode = 1; }
finally { memory?.close(); }
