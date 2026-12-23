/* the grammar client's reading of answers, and what it keeps, on samples kept here (no server) */
#include "grammar.c"
#include <assert.h>
static int parse(const char *s, int n, const char *json, int jn, Reading *r){ *r=(Reading){.s=s,.n=n}; char *c=malloc((size_t)jn); memcpy(c,json,(size_t)jn); Js j={.p=c,.e=c+jn}; int ok=js_object(&j,f_top,r); free(c); return ok; }
int main(void){
 const char *t="This are 😀 a tést. I has it.";
 const char *J="{\"software\":{\"name\":\"LanguageTool\",\"x\":[1,2.5,{\"a\":null}],\"premium\":false},\"language\":{\"name\":\"English\"},\"matches\":[{\"message\":\"Use \\u201cis\\u201d \\\"here\\\"\\n\",\"shortMessage\":\"\",\"replacements\":[{\"value\":\"is\",\"shortDescription\":\"s\"},{\"value\":\"\\ud83d\\ude00\"}],\"offset\":5,\"length\":3,\"context\":{\"text\":\"..\",\"offset\":5,\"length\":3},\"sentence\":\"x\",\"type\":{\"typeName\":\"Other\"},\"rule\":{\"id\":\"AGR\",\"description\":\"d\",\"issueType\":\"grammar\",\"category\":{\"id\":\"GRAMMAR\",\"name\":\"G\"}}},{\"message\":\"sp\",\"offset\":14,\"length\":4,\"replacements\":[],\"rule\":{\"id\":\"MORFO\",\"issueType\":\"misspelling\"}},{\"message\":\"have\",\"offset\":22,\"length\":3,\"replacements\":[{\"value\":\"have\"}],\"rule\":{\"id\":\"HAS\",\"issueType\":\"grammar\"}}],\"tail\":true}";
 Reading r; assert(parse(t,strlen(t),J,strlen(J),&r)); assert(r.nspan==2 && r.whole);
 printf("%.*s | %s | %s %s\n",r.span[0].len,t+r.span[0].at,r.span[0].message,r.span[0].repl[0],r.span[0].repl[1]);
 printf("%.*s | %s\n",r.span[1].len,t+r.span[1].at,r.span[1].message);
 assert(!strncmp(t+r.span[0].at,"are",3)&&r.span[0].len==3); assert(!strncmp(t+r.span[1].at,"has",3)); assert(r.span[0].nrepl==2);
 /* kept, moved while typing, ignored */
 state=GRAMMAR_READY; Para *p=&para[0]; p->s=strdup(t),p->n=strlen(t),p->h=hash(HASH0,t,p->n),p->done=1,p->span=r.span,p->nspan=2,p->used=1;
 const GrammarSpan *g; assert(grammar_text(t,strlen(t),&g)==2 && grammar_done(t,strlen(t)));
 const char *u="This are 😀 a very tést. I has it."; int k=grammar_text(u,strlen(u),&g); assert(k==2 && !strncmp(u+g[1].at,"has",3)); assert(!grammar_done(u,strlen(u)));
 const char *v="This is 😀 a tést. I has it."; k=grammar_text(v,strlen(v),&g); assert(k==1 && !strncmp(v+g[0].at,"has",3));
 grammar_text(t,strlen(t),&g); grammar_ignore(&g[0]); assert(grammar_text(t,strlen(t),&g)==1);
 char l[16]; lt_language("pt_BR",l,16); assert(!strcmp(l,"pt-BR")); lt_language("fr_FR",l,16); assert(!strcmp(l,"fr")); lt_language("ja",l,16); assert(!strcmp(l,"ja")); lt_language("de_DE",l,16); assert(!strcmp(l,"de-DE"));
 /* broken answers: every cut, and bytes changed */
 int n=strlen(J); for(int i=0;i<n;i++){ parse(t,strlen(t),J,i,&r); spans_free(r.span,r.nspan);} 
 srand(5); char *m=malloc(n); for(int i=0;i<300000;i++){ memcpy(m,J,n); for(int c=rand()%4+1;c--;) m[rand()%n]=rand()%3?"{}[]\",:\\u0"[rand()%10]:rand(); parse(t,strlen(t),m,n,&r); for(int q=0;q<r.nspan;q++) assert(r.span[q].at>=0&&r.span[q].at+r.span[q].len<=(int)strlen(t)); spans_free(r.span,r.nspan);} 
 char deep[5000]; memset(deep,'[',5000); memcpy(deep,"{\"a\":",5); parse(t,5,deep,5000,&r);
 puts("grammar ok"); return 0; }
