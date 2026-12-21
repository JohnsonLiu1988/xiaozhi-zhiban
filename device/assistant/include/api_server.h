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

#endif
