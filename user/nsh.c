// nsh: a small shell for xv6.
// Supports commands with arguments, < and > redirection, and
// a two-element pipeline.  Uses only stack/global storage.
//
// Written from scratch for the xv6 shell lab; the parser layout is
// inspired by the simple tokenizer in K&R's The C Programming Language
// (section 5.12) and by xv6's user/sh.c.

#include "kernel/types.h"
#include "user/user.h"
#include "kernel/fcntl.h"

#define MAXARGS 16
#define MAXLINE 256

static char line[MAXLINE];

struct scmd {
  char *argv[MAXARGS];
  int argc;
  char *infile;
  char *outfile;
};

static void
panic(char *s)
{
  fprintf(2, "nsh: %s\n", s);
  exit(1);
}

static int
isspace(char c)
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Parse one simple command starting at *pp and advance *pp past it.
// The command ends at '|', ';' or the end of the string; the delimiter
// itself is left for the caller.
static void
parse_cmd(char **pp, struct scmd *c)
{
  char *p = *pp;

  c->argc = 0;
  c->infile = 0;
  c->outfile = 0;

  for(;;){
    while(isspace(*p))
      p++;
    if(*p == 0 || *p == '|' || *p == ';')
      break;

    if(*p == '<' || *p == '>'){
      int isout = (*p == '>');
      p++;
      while(isspace(*p))
        p++;
      if(*p == 0 || *p == '|' || *p == ';' || *p == '<' || *p == '>')
        panic("missing redirection file");
      char *name = p;
      while(*p && !isspace(*p) && *p != '<' && *p != '>' && *p != '|' && *p != ';')
        p++;
      if(*p)
        *p++ = 0;
      if(isout)
        c->outfile = name;
      else
        c->infile = name;
      continue;
    }

    if(c->argc >= MAXARGS - 1)
      panic("too many arguments");
    c->argv[c->argc++] = p;
    while(*p && !isspace(*p) && *p != '<' && *p != '>' && *p != '|' && *p != ';')
      p++;
    if(*p)
      *p++ = 0;
  }
  c->argv[c->argc] = 0;
  *pp = p;
}

// Run a simple command in the current (child) process.  Never returns.
static void
run_simple(struct scmd *c)
{
  if(c->argc == 0)
    exit(0);

  if(c->infile){
    int fd = open(c->infile, O_RDONLY);
    if(fd < 0){
      fprintf(2, "nsh: cannot open %s\n", c->infile);
      exit(1);
    }
    if(fd != 0){
      close(0);
      if(dup(fd) != 0)
        panic("dup failed");
      close(fd);
    }
  }

  if(c->outfile){
    unlink(c->outfile); // xv6's open does not truncate
    int fd = open(c->outfile, O_CREATE|O_WRONLY);
    if(fd < 0){
      fprintf(2, "nsh: cannot create %s\n", c->outfile);
      exit(1);
    }
    if(fd != 1){
      close(1);
      if(dup(fd) != 1)
        panic("dup failed");
      close(fd);
    }
  }

  exec(c->argv[0], c->argv);
  fprintf(2, "nsh: exec %s failed\n", c->argv[0]);
  exit(1);
}

static void
run_one(struct scmd *c)
{
  int pid = fork();

  if(pid < 0)
    panic("fork failed");
  if(pid == 0)
    run_simple(c);
  wait(0);
}

static void
run_pipe(struct scmd *left, struct scmd *right)
{
  int p[2];
  int pid;

  if(pipe(p) < 0)
    panic("pipe failed");

  pid = fork();
  if(pid < 0)
    panic("fork failed");
  if(pid == 0){
    if(p[1] != 1){
      close(1);
      if(dup(p[1]) != 1)
        panic("dup failed");
    }
    if(p[0] != 1)
      close(p[0]);
    if(p[1] != 1)
      close(p[1]);
    run_simple(left);
  }

  pid = fork();
  if(pid < 0)
    panic("fork failed");
  if(pid == 0){
    if(p[0] != 0){
      close(0);
      if(dup(p[0]) != 0)
        panic("dup failed");
    }
    if(p[1] != 0)
      close(p[1]);
    if(p[0] != 0)
      close(p[0]);
    run_simple(right);
  }

  close(p[0]);
  close(p[1]);
  wait(0);
  wait(0);
}

static void
exec_line(char *s)
{
  char *p = s;

  for(;;){
    while(isspace(*p))
      p++;
    if(*p == 0)
      break;
    if(*p == ';'){
      p++;
      continue;
    }

    struct scmd left, right;
    parse_cmd(&p, &left);
    if(left.argc == 0 && left.infile == 0 && left.outfile == 0){
      if(*p == '|')
        panic("missing command");
      break;
    }

    if(*p == '|'){
      p++;
      parse_cmd(&p, &right);
      if(right.argc == 0)
        panic("missing command after pipe");
      run_pipe(&left, &right);
    } else {
      run_one(&left);
    }

    while(isspace(*p))
      p++;
    if(*p == ';'){
      p++;
      continue;
    }
    if(*p == 0)
      break;
    panic("syntax error");
  }
}

int
main(void)
{
  for(;;){
    fprintf(2, "@ ");
    memset(line, 0, sizeof(line));
    gets(line, sizeof(line));
    if(line[0] == 0)
      break;

    int n = strlen(line);
    while(n > 0 && (line[n-1] == '\n' || line[n-1] == '\r'))
      line[--n] = 0;
    if(n == 0)
      continue;

    // cd has to happen in the parent shell process.
    char *q = line;
    while(isspace(*q))
      q++;
    if(q[0] == 'c' && q[1] == 'd' && (q[2] == 0 || isspace(q[2]))){
      char *arg = q + 2;
      while(isspace(*arg))
        arg++;
      char *e = arg;
      while(*e)
        e++;
      while(e > arg && isspace(e[-1]))
        *--e = 0;
      if(*arg == 0)
        arg = "/";
      if(chdir(arg) < 0)
        fprintf(2, "nsh: cannot cd %s\n", arg);
      continue;
    }

    exec_line(line);
  }
  exit(0);
}
