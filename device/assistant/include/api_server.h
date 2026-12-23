#ifndef API_SERVER_H
#define API_SERVER_H

int api_server_start(void);
void api_server_stop(void);
void api_server_write_status(void);
void api_server_write_config(void);
void api_server_check_commands(void);

/* 音量键 / OSD（物理音量键与 MCP 音量工具共用）*/
int volume_adjust(int delta);                 /* 步进音量，返回实际值，失败 -1 */
void volume_osd_notify(int vol);              /* 写 /tmp/volume_osd 供 stub 显示音量条 */
void key_activity_notify(const char *source); /* 写 /tmp/key_activity 供 stub 熄屏态点亮（T5.6）*/
void fx_event_notify(const char *event);      /* 写 /tmp/fx_event 供 stub 播音效/动画（T5.8）*/
void fx_event_notify_word(const char *word);  /* 写 word <ts> <word> 供 stub 查词（T5.12）*/
void fx_event_notify_word_text(const char *text); /* 写 word_text <ts> <UTF-8 文本> 供 stub 翻译查词（P8）*/
int fx_guard_active(void);                    /* 提示音播放期/冷却期，静默拦截唤醒防自激（T5.8）*/

#endif
