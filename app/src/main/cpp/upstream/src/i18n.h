/* i18n.h — 中英文双语支持（0=中文，1=English） */
#pragma once

extern int g_lang; /* 0 = 中文，1 = English */

const char *i18n(const char *s);        /* en <-> zh 双向查表，未命中原样返回 */
const char *i18n_langname(int lang);    /* "中文" / "EN" */
void        i18n_set(int lang);
int         i18n_get(void);