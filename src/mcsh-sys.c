
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#include "mcsh.h"
#include "mcsh-sys.h"

#include "buffer.h"

static const int chunk = 128;

bool
mcsh_exec(mcsh_module* module,
          char* cmd,
          char** a,
          mcsh_value** output,
          mcsh_status* status)
{
  // Need to initialize this for GCC 11.4.0 (Dunedin Ubuntu 22.04.4)
  int exitcode = 0;
  pid_t pid = fork();
  if (pid != 0)
  {
    int wstatus;
    // Retry if a signal (e.g. Ctrl-C in an interactive session) interrupts
    while (waitpid(pid, &wstatus, 0) < 0 && errno == EINTR)
      ;
    // A command killed by a signal gives 128 + the signal, as in zsh
    exitcode = WIFSIGNALED(wstatus) ? 128 + WTERMSIG(wstatus)
                                    : WEXITSTATUS(wstatus);
  }
  else
  {
    // execvp searches PATH so "! touch f" works like a shell command.
    int err = execvp(cmd, a);
    if (err != 0)
    {
      perror("mcsh");
      exit(1);
    }
  }

  // $? reads the exit code of the last ! or sh command
  module->vm->exit_code_last = exitcode;

  mcsh_value* result = mcsh_value_new_int(exitcode);
  maybe_assign(output, result);
  status->code = MCSH_OK;
  return true;
}

static bool subcmd_parent(mcsh_module* module, mcsh_value** output,
                          int* pipefd, pid_t pid,
                          int statfd, mcsh_status* status,
                          int64_t* exit_code);

static bool subcmd_child(mcsh_module* module, mcsh_stmts* stmts,
                         mcsh_status* status, int* pipefd, int statfd);

bool
mcsh_subcmd_capture(mcsh_module* module,
                    mcsh_stmts* stmts,
                    mcsh_value** output,
                    mcsh_status* status,
                    int64_t* exit_code)
{
  int pipefd[2]; // 0=read, 1=write
  int statfd[2]; // how the code ended: 0=read, 1=write
  int rc;
  rc = pipe(pipefd);
  assert(rc == 0);
  rc = pipe(statfd);
  assert(rc == 0);
  fflush(stdout);
  fflush(stderr);
  pid_t pid = fork();
  if (pid != 0)
  {
    close(statfd[1]);
    rc = subcmd_parent(module, output, pipefd, pid, statfd[0], status,
                       exit_code);
    assert(rc);
  }
  else
  {
    close(statfd[0]);
    rc = subcmd_child(module, stmts, status, pipefd, statfd[1]);
    // The child ends here: it must not go on to run the rest of the program
    _exit(0);
  }
  return true;
}

bool
subcmd_parent(mcsh_module* module, mcsh_value** output, int* pipefd,
              pid_t pid, int statfd, mcsh_status* status,
              int64_t* exit_code)
{
  buffer B;
  buffer_init(&B, chunk);
  close(pipefd[1]);
  char t[chunk];
  while (true)
  {
    memset(t, '\0', chunk);
    ssize_t count = read(pipefd[0], t, 64);
    if (count == 0)  // EOF
      break;
    if (count == -1)
    {
      perror("mcsh:");
      abort();
    }
    buffer_cat(&B, t);
  }
  char* data = buffer_dup(&B);
  // printf("parent: read: %zi '%s'\n", total, data);
  buffer_finalize(&B);
  *output = mcsh_value_new_string(data);
  close(pipefd[0]);

  // How the code ended, as the child wrote it: ok, exit N, or exception TEXT
  char how[1024] = "";
  size_t got = 0;
  ssize_t r;
  while ((r = read(statfd, how + got, sizeof(how) - 1 - got)) > 0)
    got += r;
  how[got] = '\0';
  close(statfd);
  // exit N ends only the subshell: the parent's status stays OK, and the
  // code is given to the caller (if it asked for it)
  status->code = MCSH_OK;
  if (strncmp(how, "exit ", 5) == 0)
  {
    if (exit_code != NULL)
      *exit_code = atoll(how + 5);
  }
  else if (strncmp(how, "exception ", 10) == 0)
    mcsh_raise(status, NULL, 0, "mcsh.exception.code", "%s", how + 10);
  int wstatus;
  waitpid(pid, &wstatus, 0);
  return true;
}

bool
subcmd_child(mcsh_module* module, mcsh_stmts* stmts,
             mcsh_status* status, int* pipefd, int statfd)
{
  // printf("child\n");
  close(pipefd[0]);
  dup2(pipefd[1], 1);
  close(pipefd[1]);

  // WORKS:
  // write(1, msg, strlen(msg)+1);

  // system("echo hello");  // YES
  // execlp("sh", "sh", "-c", "echo hello", (char*) NULL); // YES
  // execlp("echo", "echo", "-n", "hello", (char*) NULL); // YES

  bool rc = mcsh_stmts_execute(module, stmts, NULL, status);
  CHECK(rc, "child error");

  fflush(stdout);
  close(pipefd[1]);

  // Tell the parent how the code ended
  char how[1024];
  if (status->code == MCSH_EXIT)
  {
    int64_t code = 0;
    if (status->value != NULL)
      mcsh_value_integer(status->value, &code);
    snprintf(how, sizeof(how), "exit %"PRId64, code);
  }
  else if (status->code == MCSH_EXCEPTION)
    snprintf(how, sizeof(how), "exception %s", status->exception->text);
  else
    snprintf(how, sizeof(how), "ok");
  ssize_t w = write(statfd, how, strlen(how));
  (void) w;
  close(statfd);
  return true;
}

static bool bg_parent(mcsh_module* module,
                      mcsh_value** output,
                      pid_t pid);

static void bg_child(mcsh_module* module, mcsh_stmts* stmts,
                     mcsh_status* status);


bool
mcsh_bg(mcsh_module* module,
        mcsh_stmts* stmts,
        mcsh_value** output,
        mcsh_status* status)
{
  mcsh_log(&module->vm->logger, MCSH_LOG_EVAL, MCSH_INFO,
           "bg ...");
  bool rc;
  pid_t pid = fork();
  if (pid != 0)
  {
    rc = bg_parent(module, output, pid);
    assert(rc);
  }
  else
  {
    bg_child(module, stmts, status);
    // bg_child should not return!
    assert(false);
  }
  status->code = MCSH_OK;
  return true;
}

static bool
bg_parent(mcsh_module* module, mcsh_value** output, pid_t pid)
{
  mcsh_value* result = mcsh_value_new_int(pid);
  mcsh_log(&module->vm->logger, MCSH_LOG_EVAL, MCSH_INFO,
           "bg_parent(): child is: %i\n", pid);
  fflush(stdout);
  // printf("bg: parent: output: %p\n", output);
    fflush(stdout);
    // printf("bg: parent: *output: %p\n", *output);
    fflush(stdout);
  maybe_assign(output, result);
  return true;
}

static void
bg_child(mcsh_module* module, mcsh_stmts* stmts,
         mcsh_status* status)
{
  pid_t pid = getpid();
  mcsh.pid                    = pid;
  module->vm->logger.pid      = pid;
  module->vm->logger.show_pid = true;
  mcsh_log(&module->vm->logger, MCSH_LOG_EVAL, MCSH_INFO,
           "bg_child: pid: %i", pid);
  mcsh_value* result = NULL;
  bool rc = mcsh_stmts_execute(module, stmts, &result, status);
  valgrind_assert_msg(rc, "bg child error!");
  mcsh_log(&module->vm->logger, MCSH_LOG_EVAL, MCSH_INFO,
           "bg_child: exit.");
  // The job's exit code, as wait reports it: exit N gives N, an exception
  // gives 1, and otherwise the value of the last command (a program's exit
  // status, from the ! builtin)
  int64_t code = 0;
  if (status->code == MCSH_EXIT && status->value != NULL)
    mcsh_value_integer(status->value, &code);
  else if (status->code == MCSH_EXCEPTION)
    code = 1;
  else if (result != NULL)
    mcsh_value_integer(result, &code);
  exit((int) code);
}
