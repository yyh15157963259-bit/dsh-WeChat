"""Automatic social conversations exclude official and reserved services."""
SYSTEM_WECHAT_USERNAMES=frozenset([
    'weixin','weixinreminder','notifymessage','notification_messages',
    'filehelper','fmessage','medianote','newsapp','floatbottle',
    'qmessage','tmessage','qqmail','feedsapp','voiceinputapp',
    'blogapp','facebookapp','brandsessionholder',
])
def is_social_talker(username):
    if not isinstance(username,str) or not username or len(username)>256:
        return False
    value=username.lower()
    if value in SYSTEM_WECHAT_USERNAMES or value.startswith('gh_'):
        return False
    if value.endswith('@chatroom'):
        return len(value)>9
    return '@' not in value
