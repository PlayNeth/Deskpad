#include "spell.h"
#include "ui.h"
#include "i18n.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static void go(void){
 static const char *t[]={"O guardachuva estava na casa, não quiz fazê-lo. PlayNeth fez!","This is a sentense with teh wrong words, don't don’t dont","visite https://exemplo.com.br/caminhu e abra arquivu.txt foo_bar x86_64 --optin $VARX camelCaseWord NASAA","Привет мир 日本語のテキスト ภาษาไทย","pré-venda guarda-chuvva Anti-Vírus'x 'aspas' “palavras” d'água","\xff\xfe abc\x80 xyzzyq","Deskpad's zeta (http://ab.cd/efgx) [lnik](http://exmaple.com/xyzz) 'coment',mistaek/worng","A a é e-mail Área ÁREAX naïve",NULL};
 for(int i=0;t[i];i++){SpellSpan o[32];int n=spell_text(t[i],strlen(t[i]),o,32);printf("%s [%s]\n   ->",t[i],spell_language_of(t[i],strlen(t[i])));for(int k=0;k<n;k++){char s[8][SPELL_WORD];int m=spell_suggest(t[i]+o[k].at,o[k].len,spell_language_of(t[i],strlen(t[i])),s,4);printf(" <%.*s>",o[k].len,t[i]+o[k].at);for(int j=0;j<m;j++)printf(" %s",s[j]);}puts("");}
 SpellLang l[64];int n=spell_installed(l,64);for(int i=0;i<n;i++)printf("%s=%s; ",l[i].code,l[i].name);puts("");
 spell_add("PlayNeth",8);spell_add("deskpadx",8);printf("add %d %d %d\n",spell_ok("PlayNeth",8),spell_ok("Deskpadx",8),spell_ok("playneth",8));
 srand(3);for(int i=0;i<200000;i++){char b[64];int m=rand()%64;for(int k=0;k<m;k++)b[k]=rand()%4?"ab-'.: /\xe2\x80\x99\xc3\xa9Z9"[rand()%16]:rand();char*h=malloc(m+1);memcpy(h,b,m);SpellSpan o[8];int c=spell_text(h,m,o,8);for(int k=0;k<c;k++)if(o[k].at<0||o[k].len<=0||o[k].at+o[k].len>m)abort();free(h);}
 puts("fuzz ok");ui_quit();exit(0);}
int main(void){ui_init();setvbuf(stdout,0,_IONBF,0);printf("avail %d\n",spell_available());ui_show(ui_window("t",50,50,1));spell_start(go);ui_run();}
