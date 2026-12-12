#pragma once
#ifdef __cplusplus
extern "C" {
#endif
extern const char *const sz_commands[];
const char *sz_title(int index,int russian);
char *sz_suggest(const char *const *paths, unsigned n, const char *dest, const char *extension);
char *sz_folder(const char *path);
void sz_free(char *s);
typedef void (*sz_item)(const char *verb, const char *text, void *data);
unsigned sz_actions(const char *const *paths,unsigned n,const char *dest,int ru,sz_item action,void *data);
#ifdef __cplusplus
}
#endif
