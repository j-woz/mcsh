
/**
   MCSH C
*/

#define _GNU_SOURCE // for asprintf(), vasprintf()
#include <alloca.h>
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <sys/stat.h>

#include "config.h"
#include "strlcpyj.h"

#include "lookup.h"

#include "mcsh.h"
#include "exceptions.h"
#include "builtins.h"
#include "mcsh-iface.h"
#include "mcsh-sys.h"
#include "mcsh-preprocess.h"

#include "mcsh-expr-parser.h"

// For mcsh-script.l
extern int mcsh_script_parse(void);
extern int mcsh_script_lex_destroy(void);

// For mcsh-expr.l
extern int mcsh_expr_parse(void);

mcsh_system mcsh;

/** Contains mcsh_things - TODO: remove this */
static list_array terms_in;

int mcsh_script_get_lineno(void);

mcsh_value mcsh_null;
char mcsh_null_string[] = "mcsh.NULL";

/** Counter for miscellaneous identifiers */
uint64_t unique_id = 1;

/** thing->type as string */
static void
thing_str(mcsh_thing* thing, char* output)
{
  if (thing == NULL)
  {
    sprintf(output, "NULL");
    return;
  }

  lookup_entry L[8] =
    {{MCSH_THING_NULL,   "NULL"  },
     {MCSH_THING_TOKEN,  "TOKEN" },
     {MCSH_THING_STMT,   "STMT"  },
     {MCSH_THING_BLOCK,  "BLOCK" },
     {MCSH_THING_SUBCMD, "SUBCMD"},
     {MCSH_THING_SUBFUN, "SUBFUN"},
     {MCSH_THING_MODULE, "MODULE"},
     lookup_sentinel
    };
  char* t = lookup_by_code(L, thing->type);
  valgrind_assert_msg(t != NULL,
                      "thing_str(): unknown thing->type: %i\n",
                      thing->type);
  strcpy(output, t);
}

static bool system_init(mcsh_system* state);

bool
mcsh_init()
{
  shell_pwd_init();  // PWD must be right before any code reads it
  bool rc = system_init(&mcsh);
  if (!rc) return false;
  mcsh_builtins_init();
  list_array_init(&terms_in, 16);
  mcsh_null.type = MCSH_VALUE_STRING;
  mcsh_null.string = mcsh_null_string;
  return true;
}

void
mcsh_help()
{
  printf("mcsh: usage:                        \n"
         "      -h         help               \n"
         "      -B         build information  \n"
         "      -v         version            \n"
         "      -c CMD     run command string \n"
         );
}

// Build information comes from config.h (configure.ac) and from
// AM_CFLAGS (Makefile.am):
#ifndef MCSH_BUILD_CONFIGURE_DATE
#error "config.h has no build information: run ./configure again"
#endif
#ifndef MCSH_BUILD_AM_CFLAGS
#define MCSH_BUILD_AM_CFLAGS "unknown"
#endif

static void
build_line(const char* label, const char* value)
{
  printf("  %-20s %s\n", label, value[0] != '\0' ? value : "(none)");
}

static void unicode_info(void);

/** mcsh -B: report how this mcsh was configured and built */
static void
mcsh_build_info(void)
{
  const char* rl = mcsh_iface_readline_version();
  printf("%s build information:\n", PACKAGE_STRING);
  build_line("configured",     MCSH_BUILD_CONFIGURE_DATE);
  build_line("compiled",       __DATE__ " " __TIME__);
  build_line("git commit",     MCSH_BUILD_GIT " (when configured)");
  build_line("configure args", MCSH_BUILD_CONFIGURE_ARGS);
  build_line("prefix",         MCSH_BUILD_PREFIX);
  build_line("host",           MCSH_BUILD_HOST);
  build_line("C compiler",     MCSH_BUILD_CC);
  build_line("  version",      MCSH_BUILD_CC_VERSION);
  build_line("CPPFLAGS",       MCSH_BUILD_CPPFLAGS);
  build_line("CFLAGS",         MCSH_BUILD_CFLAGS);
  build_line("AM_CFLAGS",      MCSH_BUILD_AM_CFLAGS);
  build_line("LDFLAGS",        MCSH_BUILD_LDFLAGS);
  build_line("LIBS",           MCSH_BUILD_LIBS);
  build_line("lexer",          MCSH_BUILD_LEX);
  build_line("parser",         MCSH_BUILD_YACC);
  build_line("readline",       rl != NULL ? "yes" : "no");
  build_line("  configure",    MCSH_BUILD_READLINE);
  build_line("  library",      rl != NULL ? rl : "none");
#ifdef HAVE_READLINE_HISTORY
  build_line("  history",      "yes");
#else
  build_line("  history",      "no");
#endif
  unicode_info();
}

/** An environment variable's value for mcsh -B, or (unset) */
static const char*
env_value(const char* name)
{
  const char* v = getenv(name);
  return (v == NULL) ? "(unset)" : v;
}

/** The end of mcsh -B: whether Unicode features are on in this
    environment, and the variables that decide it */
static void
unicode_info(void)
{
  bool on = mcsh_unicode();
  printf("Unicode in this environment:\n");
  build_line("MCSH_UNICODE",       env_value("MCSH_UNICODE"));
  build_line("MCSH_UNICODE_FORCE", env_value("MCSH_UNICODE_FORCE"));
  build_line("TERM",               env_value("TERM"));
  build_line("LC_ALL",             env_value("LC_ALL"));
  build_line("LC_CTYPE",           env_value("LC_CTYPE"));
  build_line("LANG",               env_value("LANG"));
  build_line("locale codeset",     mcsh_locale_codeset());
  printf("  Unicode is %s (%s)\n", on ? "enabled" : "disabled",
         mcsh_unicode_reason());
}

void
mcsh_status_init(mcsh_status* status)
{
  status->code      = MCSH_PROTO;
  status->exception = NULL;
  status->value     = NULL;
}

/**
   Note: This transfers ownership of the cmd strings to the
         cmd_line argv
*/
void
mcsh_handle_cmd_string(list_array* cmd_tmp, mcsh_cmd_line* cmd)
{
  if (cmd_tmp->size == 0) return;

  // User requested strings with -c
  cmd->mode = MCSH_MODE_STRING;
  cmd->argc = cmd_tmp->size;
  cmd->argv = malloc_checked(sizeof(char*) * (cmd_tmp->size+1));
  size_t i = 0;
  for ( ; i < cmd_tmp->size; i++)
  {
    cmd->argv[i] = cmd_tmp->data[i];
  }
  cmd->argv[i] = NULL;
}

bool
mcsh_parse_options(unsigned int argc, char* argv[],
                   mcsh_cmd_line* cmd, char* error_msg)
{
  list_array cmd_tmp;
  list_array_init(&cmd_tmp, 0);
  while (true)
  {
    // Leading '+': stop at the first non-option (the script name) so that
    // flags meant for the script (e.g. -f -x) are passed through untouched.
    int c = getopt(argc, argv, "+Bc:hv");
    if (c == -1) break;
    switch (c)
    {
      case 'h':
        mcsh_help();
        exit(EXIT_SUCCESS);
      case 'B':
        mcsh_build_info();
        exit(EXIT_SUCCESS);
      case 'v':
        printf("%s\n", PACKAGE_VERSION);
        exit(EXIT_SUCCESS);
      case 'c':
        list_array_add(&cmd_tmp, strdup(optarg));
        break;
      default:
        sprintf(error_msg, "unknown flag: %c", c);
    }
  }
  mcsh_handle_cmd_string(&cmd_tmp, cmd);
  list_array_finalize(&cmd_tmp);
  return true;
}

/** Handle K1=V1 K2=V2 script.mc arg1 arg2 ,
    producing a cmd_line
 */
bool
mcsh_parse_args(unsigned int argc, char* argv[],
                mcsh_cmd_line* cmd, char* error_msg)
{
  unsigned int index = 1;
  char key[1024];
  strcpy(cmd->mcsh_command, argv[0]);
  for ( ; index < argc; index++)
  {
    char* p;
    if ((p = strstr(argv[index], "=")))
    {
      size_t key_length = p - argv[index];
      strlcpyj(key, argv[index], key_length+1);
      printf("key: '%s'\n", key);
      char* value = strdup(argv[index] + key_length+1);
      printf("value: '%s'\n", value);
      strmap_add(&cmd->globals, key, value);
    }
    else break;
  }

  cmd->argc = argc - index;
  if (argc - index > 0)
  {
    /* printf("argc:  %u\n", argc); */
    /* printf("index: %u\n", index); */
    cmd->argv = calloc(cmd->argc + 1, sizeof(char*));
    char* script = argv[index];
    cmd->argv[0] = script;
    FILE* fp = fopen(script, "r");
    if (fp == NULL)
    {
      sprintf(error_msg, "could not run '%s': %s",
              script, strerror(errno));
      return false;
    }
    cmd->mode = MCSH_MODE_SCRIPT;
    cmd->stream = fp;
  }
  else
  {
    // printf("using stdin\n");
    cmd->argv = calloc(1, sizeof(char*));
    cmd->stream = stdin;
    cmd->mode = MCSH_MODE_INTERACTIVE;
    cmd->argv[0] = "stdin";
  }

  // The start of the script args:
  unsigned int arg_offset = index;
  // printf("arg_offset: %u\n", arg_offset);
  for (int i = 1; arg_offset + i < argc; i++)
  {
    // printf("argv %u = '%s'\n", i, argv[arg_offset+i]);
    cmd->argv[i] = argv[arg_offset+i];
  }
  return true;
}

static void parse_state_init(mcsh_parse_state* parse_state);

static bool
system_init(mcsh_system* sys)
{
  sys->pid = getpid();
  bool rc = mcsh_log_init(&sys->logger, sys->pid, MCSH_WARN);
  mcsh_log(&sys->logger, MCSH_LOG_SYSTEM, MCSH_DEBUG,
           "PID: %i", sys->pid);
  sys->vm_count = 0;
  parse_state_init(&sys->parse_state);
  sys->vm_capacity = 4;
  sys->vms = calloc_checked(sizeof(mcsh_vm*), sys->vm_capacity);
  return rc;
}

void vm_add(mcsh_vm* vm);

void
mcsh_vm_init(mcsh_vm* vm)
{
  vm_add(vm);
  mcsh_log_init(&vm->logger, mcsh.pid, MCSH_INFO);
  table_init(&vm->globals, 128);
  vm->main = malloc_checked(sizeof(mcsh_module));
  list_array_init(&vm->path, 4);
  mcsh_module_init(vm->main, vm);
  mcsh_entry* entry = malloc_checked(sizeof(mcsh_entry));
  vm->entry_main = entry;
  mcsh_entry_init_module(entry, vm->main, NULL);
  mcsh_stack_init(&vm->stack, vm);
  vm->stack.current = entry;
  mcsh_data_init(vm);
  memset(vm->jobs, 0, sizeof(vm->jobs));
  vm->exit_code_last = 0;
  vm->execute = true;
}

void
vm_add(mcsh_vm* vm)
{
  size_t i;
  for (i = 0; i < mcsh.vm_capacity; i++)
  {
    if (mcsh.vms[i] == NULL)
    {
      goto done;
    }
  }
  // No slot for a VM!
  mcsh.vm_capacity = mcsh.vm_capacity * 2;
  mcsh.vms = realloc_checked(mcsh.vms,
                             mcsh.vm_count * sizeof(mcsh_vm*));
  done:
  vm->id = i;
  mcsh.vms[vm->id] = vm;
  mcsh.vm_count++;
  mcsh_log(&mcsh.logger, MCSH_LOG_SYSTEM, MCSH_DEBUG,
           "VM ID: %zi", vm->id);
}

void
mcsh_cmd_line_init(mcsh_cmd_line* cmd)
{
  cmd->mode = MCSH_MODE_PROTO;
  strmap_init(&cmd->globals, 4);
}

void
mcsh_cmd_line_finalize(mcsh_cmd_line* cmd)
{
  strmap_finalize(&cmd->globals);
}

mcsh_value* mcsh_value_new_list_charppc(mcsh_vm* vm,
                                              int argc, char** argv);

static bool vm_init_path(mcsh_vm* vm);

void
mcsh_vm_init_argv(mcsh_vm* vm, int argc, char** argv)
{
  mcsh_vm_init(vm);
  mcsh_log(&vm->logger, MCSH_LOG_CORE, MCSH_INFO,
           "vm_init_argv: argc=%i", argc);
  strmap parameters;
  strmap_init(&parameters, 4);
  mcsh_module* module_mcsh = malloc(sizeof(*module_mcsh));
  mcsh_module_init(module_mcsh, vm);
  mcsh_value* module_mcsh_value = mcsh_value_new_module(vm, module_mcsh);
  /* strmap_add(&parameters, "mcsh.argc", mcsh_value_construct_int(argc)); */
  /* strmap_add(&parameters, "mcsh.argv", */
  /*            mcsh_value_construct_list_charppc(vm, argc, argv)); */
  strmap_add(&module_mcsh_value->module->vars,
             "argc", mcsh_value_new_int(argc));
             strmap_add(&module_mcsh_value->module->vars,
                        "version", mcsh_value_new_string(PACKAGE_VERSION));
             strmap_add(&module_mcsh_value->module->vars,
                        "githash", mcsh_value_new_string(MCSH_BUILD_GIT));
  strmap_add(&module_mcsh_value->module->vars,
             "argv" , mcsh_value_new_list_charppc(vm, argc, argv));

  strmap_add(&parameters, "mcsh", module_mcsh);
  mcsh_assign_specials(vm, &parameters);
}

static void add_globals(mcsh_vm* vm, strmap* map);

void
mcsh_vm_init_cmd(mcsh_vm* vm, mcsh_cmd_line* cmd)
{
  mcsh_vm_init(vm);
  mcsh_log(&vm->logger, MCSH_LOG_SYSTEM, MCSH_INFO,
           "vm_init_cmd: argc=%u", cmd->argc);
  // TODO: dup these:
  vm->argc = cmd->argc;
  vm->argv = cmd->argv;
  strmap parameters;
  strmap_init(&parameters, 4);

  mcsh_module* module_mcsh = malloc(sizeof(*module_mcsh));
  mcsh_module_init(module_mcsh, vm);
  mcsh_value* module_mcsh_value = mcsh_value_new_module(vm, module_mcsh);
  /* strmap_add(&parameters, "mcsh.argc", mcsh_value_construct_int(argc)); */
  /* strmap_add(&parameters, "mcsh.argv", */
  /*            mcsh_value_construct_list_charppc(vm, argc, argv)); */
  strmap_add(&module_mcsh_value->module->vars,
             "argc", mcsh_value_new_int(cmd->argc));
             strmap_add(&module_mcsh_value->module->vars,
                        "version", mcsh_value_new_string(PACKAGE_VERSION));
             strmap_add(&module_mcsh_value->module->vars,
                        "githash", mcsh_value_new_string(MCSH_BUILD_GIT));
  strmap_add(&module_mcsh_value->module->vars,
             "argv" ,
             mcsh_value_new_list_charppc(vm, cmd->argc,
                                               cmd->argv));
  strmap_add(&parameters, "mcsh", module_mcsh_value);

  /* strmap_add(&parameters, "mcsh.argc", */
  /*            mcsh_value_construct_int(cmd->argc)); */
  /* strmap_add(&parameters, "mcsh.argv", */
  /*            mcsh_value_construct_list_charppc(vm, cmd->argc, */
  /*                                                  cmd->argv)); */

  vm_init_path(vm);
  mcsh_assign_specials(vm, &parameters);
  strmap_finalize(&parameters);
  add_globals(vm, &cmd->globals);
}

static bool
vm_init_path(mcsh_vm* vm)
{
  mcsh_log(&vm->logger, MCSH_LOG_CORE, MCSH_INFO,
           "vm_init_path: argc=%i", vm->argc);
  if (vm->argc == 0) return true;
  char* filename = vm->argv[0];
  struct stat s;
  int rc = stat(filename, &s);
  if (rc == -1)
  {
    mcsh_log(&vm->logger, MCSH_LOG_CORE, MCSH_INFO,
             "vm_init_path(): user script does not exist: '%s'",
             filename);
    return false;
  }

  char p[PATH_MAX];
  strcpy(p, filename);
  parent(p);
  mcsh_log(&vm->logger, MCSH_LOG_CORE, MCSH_INFO,
           "adding to path: '%s'", p);
  list_array_add(&vm->path, strdup(p));

  return true;
}

static void
add_globals(mcsh_vm* vm, strmap* map)
{
  mcsh_logger* logger = &vm->logger;
  for (size_t i = 0; i < map->size; i++)
  {
    char* key = map->keys[i];
    char* data = map->data[i];
    mcsh_value* value = mcsh_value_new_string(data);
    LOG(MCSH_LOG_DATA, MCSH_DEBUG,
        "add_global: '%s'='%s'\n", key, data);
    table_add(&vm->globals, key, value);
    // The globals table holds a reference: replacing this global
    // later (mcsh_set_value()) drops it.
    mcsh_value_grab(logger, value);
  }
}

static void
parse_state_init(mcsh_parse_state* parse_state)
{
  parse_state->target = NULL;
  parse_state->id     = 0;
  parse_state->status = MCSH_PARSE_NONE;
  parse_state->output = NULL;
}

static void mcsh_stmts_init(mcsh_stmts* stmts);

void
mcsh_module_init(mcsh_module* module, mcsh_vm* vm)
{
  module->vm = vm;
  strcpy(module->source, "proto");
  strcpy(module->name,   "proto");
  module->instruction = 0;
  mcsh_stmts_init(&module->stmts);
  strmap_init(&module->vars, 4);
}

void
mcsh_stack_init(mcsh_stack* stack, mcsh_vm* vm)
{
  stack->vm = vm;
  stack->current = NULL;
}

void mcsh_entry_init_module(mcsh_entry* entry,
                            mcsh_module* module,
                            mcsh_entry* parent);

static mcsh_entry*
mcsh_entry_construct_module(mcsh_module* module,
                            mcsh_entry* parent)
{
  mcsh_entry* entry = malloc(sizeof(*entry));
  mcsh_entry_init_module(entry, module, parent);
  return entry;
}

static inline void mcsh_entry_init(mcsh_entry* entry,
                                   mcsh_entry* parent);

void
mcsh_entry_init_module(mcsh_entry* entry,
                       mcsh_module* module,
                       mcsh_entry* parent)
{
  mcsh_entry_init(entry, parent);
  entry->type = MCSH_ENTRY_MODULE;
  entry->stack  = &module->vm->stack;
  entry->depth  = 1;
  entry->args   = NULL;  // NYI - program argv
  entry->shift  = 0;
  entry->module = module;
}

static void
mcsh_entry_init_frame(mcsh_entry* entry, mcsh_entry* parent)
{
  mcsh_entry_init(entry, parent);
  entry->type   = MCSH_ENTRY_FRAME;
  entry->stack  = parent->stack;
  entry->depth  = parent->depth+1;
  entry->args   = NULL;
  entry->shift  = 0;
  entry->module = parent->module;
}

static void
mcsh_entry_init_scope(mcsh_entry* entry, mcsh_entry* parent)
{
  mcsh_entry_init(entry, parent);
  entry->type   = MCSH_ENTRY_SCOPE;
  entry->stack  = parent->stack;
  entry->depth  = parent->depth+1;
  entry->args   = parent->args;
  entry->shift  = parent->shift;
  entry->module = parent->module;
}

static void
mcsh_entry_init_macro(mcsh_entry* entry, mcsh_entry* parent)
{
  mcsh_entry_init(entry, parent);
  entry->type   = MCSH_ENTRY_MACRO;
  entry->stack  = parent->stack;
  entry->depth  = parent->depth+1;
  entry->args   = parent->args;
  entry->shift  = parent->shift;
  entry->module = parent->module;
}

mcsh_entry*
mcsh_entry_module(mcsh_entry* entry)
{
  while (entry != NULL && entry->type != MCSH_ENTRY_MODULE)
    entry = entry->parent;
  return entry;
}

/** Build a module's argument list from the vm's argv: element 0 is
    the script name (argv[0]), then the script's arguments. */
static list_array*
module_args_from_argv(mcsh_vm* vm)
{
  size_t n = 0;
  if (vm->argv != NULL)
    while (vm->argv[n] != NULL) n++;
  list_array* L = list_array_construct(n > 0 ? n : 1);
  for (size_t i = 0; i < n; i++)
    list_array_add(L, mcsh_value_new_string(vm->argv[i]));
  return L;
}

list_array*
mcsh_args(mcsh_entry* entry, mcsh_entry** owner)
{
  // Inplace and macro calls run in a scope that shares its caller's
  // arguments: skip up to the frame or module that owns them.
  while (entry != NULL &&
         (entry->type == MCSH_ENTRY_SCOPE ||
          entry->type == MCSH_ENTRY_MACRO))
    entry = entry->parent;
  if (owner != NULL) *owner = entry;
  if (entry == NULL) return NULL;
  if (entry->args == NULL && entry->type == MCSH_ENTRY_MODULE)
    entry->args = module_args_from_argv(entry->stack->vm);
  return entry->args;
}

static inline void
mcsh_entry_init(mcsh_entry* entry, mcsh_entry* parent)
{
  entry->id = unique_id++;
  // If parent is NULL, this is the main module
  entry->parent = parent;
  strmap_init(&entry->vars, 4);
}

void
mcsh_log_line(mcsh_module* module, const char* code)
{
  if (mcsh_log_check(&module->vm->logger, MCSH_LOG_PARSE, MCSH_WARN))
  {
    printf("--\n%s\n--\n", code);
    mcsh_module_print(module, 0);
  }
}

/**
   foundname: output buffer for located file in vm.path.
   Should be allocated by user to PATH_MAX
   @return True if found else false.
*/
static bool resolve_import(mcsh_vm* vm, const char* name,
                           bool add_suffix, char* foundname);

bool
mcsh_import(mcsh_module* caller, const char* name,
            mcsh_value** output, mcsh_status* status)
{
  mcsh_vm* vm = caller->vm;
  mcsh_log(&vm->logger, MCSH_LOG_MODULE, MCSH_INFO,
           "attempt import: '%s'", name);

  char foundname[PATH_MAX];
  bool found = resolve_import(vm, name, true, foundname);
  if (! found)
  {
    mcsh_raise(status, NULL, 0, "mcsh.import_failed",
               "import error for '%s'", name);
    return true;
  }
  mcsh_log(&vm->logger, MCSH_LOG_MODULE, MCSH_INFO,
           "import resolved: '%s'", foundname);
  FILE* fp = fopen(foundname, "r");
  if (fp == NULL)
  {
    char* msg = strerror(errno);
    mcsh_raise(status, NULL, 0, "mcsh.import_failed",
               "import error for '%s': %s", name, msg);
    return true;
  }
  char* code = slurp_fp(fp);
  mcsh_module* module = malloc_checked(sizeof(*module));
  mcsh_module_init(module, vm);
  mcsh_module_parse(foundname, name, code, module);
  mcsh_entry* entry = mcsh_entry_construct_module(module,
                                                  vm->stack.current);
  vm->stack.current = entry;
  mcsh_module_execute(module, output, status);
  // TODO: release entry->vars
  vm->stack.current = entry->parent;

  mcsh_value* value = mcsh_value_new_module(vm, module);
  strmap_add(&vm->stack.current->vars, name, value);
  mcsh_log(&vm->logger, MCSH_LOG_MODULE, MCSH_INFO,
           "added: '%s'", name);
  value->refs++;

  status->code = MCSH_OK;
  return true;
}

bool mcsh_source_parse(const char* source,
                       char* code,
                       mcsh_module* module,
                       mcsh_stmts* stmts);

bool
mcsh_source(mcsh_module* caller, const char* name,
            mcsh_value** output, mcsh_status* status)
{
  mcsh_vm* vm = caller->vm;
  mcsh_log(&vm->logger, MCSH_LOG_MODULE, MCSH_INFO,
           "attempt source: '%s'", name);

  char foundname[PATH_MAX];
  bool found = resolve_import(vm, name, false, foundname);
  if (! found)
  {
    mcsh_raise(status, NULL, 0, "mcsh.source_failed",
               "source error for '%s'", name);
    return true;
  }
  mcsh_log(&vm->logger, MCSH_LOG_MODULE, MCSH_INFO,
           "resolved source: '%s'", foundname);
  FILE* fp = fopen(foundname, "r");
  if (fp == NULL)
    RAISE(status, NULL, 0, "mcsh.source_failed",
          "source error for '%s': %s", name, strerror(errno));

  char* code = slurp_fp(fp);

  mcsh_stmts stmts;
  mcsh_stmts_init(&stmts);

  mcsh_source_parse(foundname, code, caller, &stmts);

  mcsh_stmts_execute(caller, &stmts, output, status);

  status->code = MCSH_OK;
  return true;
}

bool
mcsh_run_start_file(mcsh_vm* vm)
{
  // ~/.config/mcsh/start.mc, run in the main module at VM start.
  // Absent is normal: nothing to do.  MCSH_AUTO=0 skips all
  // automatic files (this one, and any added later).
  bool automatic = true;
  if (! getenv_boolean("MCSH_AUTO", true, &automatic))
    automatic = true;
  if (! automatic) return true;
  const char* home = getenv("HOME");
  if (home == NULL) return true;
  char path[PATH_MAX];
  snprintf(path, sizeof(path), "%s/.config/mcsh/start.mc", home);
  FILE* fp = fopen(path, "r");
  if (fp == NULL) return true;

  char* code = slurp_fp(fp);
  fclose(fp);
  mcsh_log(&vm->logger, MCSH_LOG_MODULE, MCSH_INFO,
           "running start file: '%s'", path);

  mcsh_stmts stmts;
  mcsh_stmts_init(&stmts);
  mcsh_source_parse(path, code, vm->main, &stmts);

  mcsh_status status;
  mcsh_status_init(&status);
  mcsh_value* output = NULL;
  mcsh_stmts_execute(vm->main, &stmts, &output, &status);
  // A failing start file is reported; the session still starts.
  if (status.code == MCSH_EXCEPTION)
    fprintf(stderr, "mcsh: %s: %s\n", path,
            status.exception->tag);
  return true;
}

bool
mcsh_eval(mcsh_module* caller, char* code,
          mcsh_value** output, mcsh_status* status)
{
  mcsh_vm* vm = caller->vm;
  mcsh_log(&vm->logger, MCSH_LOG_MODULE, MCSH_INFO, "eval ...");

  mcsh_stmts stmts;
  mcsh_stmts_init(&stmts);

  mcsh_source_parse("(eval)", code, caller, &stmts);

  mcsh_stmts_execute(caller, &stmts, output, status);

  status->code = MCSH_OK;
  return true;
}

static bool
resolve_import(mcsh_vm* vm, const char* name,
               bool add_suffix, char* foundname)
{
  size_t path_max = (size_t) PATH_MAX;
  struct stat s;
  for (int i = vm->path.size - 1; i >= 0; i--)
  {
    char* p = &foundname[0];
    append(p, vm->path.data[i], path_max);
    append(p, "/",              path_max);
    append(p, name,             path_max);
    if (add_suffix) append(p, ".mc", path_max);
    printf("try: %s\n", foundname);
    int rc = stat(foundname, &s);
    if (rc == 0)
    {
      printf("found.\n");
      return true;
    }
  }
  return false;
}

void mcsh_stmts_finalize(mcsh_module* module, mcsh_stmts* stmts);

void
mcsh_module_finalize(mcsh_module* module)
{
  mcsh_log(&module->vm->logger, MCSH_LOG_DATA, MCSH_INFO,
           "module_finalize: %s", module->name);
  strmap_finalize(&module->vars);
  mcsh_stmts_finalize(module, &module->stmts);
}

static void
mcsh_stmts_init(mcsh_stmts* stmts)
{
  list_array_init(&stmts->stmts, 8);
}

void mcsh_stmt_free(mcsh_module* module, mcsh_stmt* stmt);

void
mcsh_stmts_finalize(mcsh_module* module, mcsh_stmts* stmts)
{
  // printf("stmts_finalize: %zi\n", stmts->stmts.size);
  for (size_t i = 0; i < stmts->stmts.size; i++)
    mcsh_stmt_free(module, stmts->stmts.data[i]);
  list_array_finalize(&stmts->stmts);
}

void mcsh_thing_free(mcsh_thing* thing);

static void value_free_list(mcsh_logger* logger, mcsh_value* value);

static inline void
value_free(mcsh_logger* logger, mcsh_value* value)
{
  char name[64];

  switch (value->type)
  {
    case MCSH_VALUE_STRING:
    {
      mcsh_log(logger, MCSH_LOG_MEM, MCSH_INFO,
               "value_free: \"%s\"", value->string);
      free(value->string);
      break;
    }
    case MCSH_VALUE_LIST:
    {
      mcsh_log(logger, MCSH_LOG_MEM, MCSH_INFO,
               "value_free: %p list (%zi)",
               value, value->list->size);
      value_free_list(logger, value);
      break;
    }
    default:
    {
      mcsh_value_type_name(value->type, name);
      mcsh_log(logger, MCSH_LOG_MEM, MCSH_INFO,
               "value_free: skip: %p %s", value, name);
    }
  }
  free(value);
}

void
mcsh_value_free(mcsh_logger* logger, mcsh_value* value)
{
  value_free(logger, value);
}

void
mcsh_value_free_void(mcsh_logger* logger, void* p)
{
  mcsh_value* v = (mcsh_value*) p;
  value_free(logger, v);
}

static void
value_free_list(mcsh_logger* logger, mcsh_value* value)
{
  list_array* L = value->list;
  LOG(MCSH_LOG_MEM, MCSH_INFO, "free_list: %p", L);
  for (size_t i = 0; i < L->size; i++)
  {
    void* p = L->data[i];
    LOG(MCSH_LOG_MEM, MCSH_INFO, "drop_list: %zi: %p", i, p);
    mcsh_value_drop(logger, p);
  }
  list_array_free(L);
}

void
mcsh_stmt_free(mcsh_module* module, mcsh_stmt* stmt)
{
  mcsh_log(&module->vm->logger, MCSH_LOG_MEM, MCSH_INFO,
           "stmt_free(): %zi", stmt->things.size);
  list_array* L = &stmt->things;
  for (size_t i = 0; i < L->size; i++)
    mcsh_thing_free(L->data[i]);
  list_array_finalize(L);
  free(stmt);
}

void
stmts_free(mcsh_module* module, mcsh_stmts* stmts)
{
  for (size_t i = 0; i < stmts->stmts.size; i++)
    mcsh_stmt_free(module, stmts->stmts.data[i]);
}

static void
thing_subfun_free(mcsh_module* module, mcsh_subfun* subfun)
{
  stmts_free(module, &subfun->stmts);
  free(subfun);
}

void
mcsh_thing_free(mcsh_thing* thing)
{
  char string[64];
  mcsh_log(&thing->module->vm->logger, MCSH_LOG_MEM, MCSH_INFO,
           "thing_free(%p)");
  switch (thing->type)
  {
    case MCSH_THING_TOKEN:
    {
      free(thing->data.token->text);
      free(thing->data.token->doc);
      free(thing->data.token);
      break;
    }
    case MCSH_THING_SUBFUN:
    {
      thing_subfun_free(thing->module, thing->data.subfun);
      break;
    }
    default:
    {
      thing_str(thing, string);
      mcsh_log(&thing->module->vm->logger, MCSH_LOG_MEM, MCSH_INFO,
               "thing_free(): must free: %s", string);
    }
  }
  free(thing);
}

static inline void
mcsh_stmt_init(mcsh_stmt* stmt,
               mcsh_module* module, mcsh_thing* parent,
               int line)
{
  list_array_init(&stmt->things, 2);
  stmt->module = module;
  stmt->parent = parent;
  stmt->line   = line;
}

/** Get a unique object id for each parsed item */
static inline int
parse_id (void)
{
  return ++mcsh.parse_state.id;
}

void mcsh_script_source_set(char* text);
bool mcsh_script_preprocess(char* code);
void mcsh_script_clean(void);

// In mcsh-expr.l
void mcsh_expr_source_set(char* text);

void mcsh_node_print(mcsh_node* node, int indent);
static void mcsh_node_to_module(mcsh_module* module,
                                mcsh_thing* parent,
                                mcsh_node* node);

/**
   source: The filename or (stdin)
   name:   The module name
   code:   The code
   module: The module into which to put the AST
*/
bool
mcsh_module_parse(const char* source,
                  const char* name,
                  char* code,
                  mcsh_module* module)
{
  mcsh_logger* logger = &module->vm->logger;
  LOG(MCSH_LOG_PARSE, MCSH_DEBUG, "module_parse: %s", source);
  strcpy(mcsh.parse_state.source, source);
  strcpy(module->source,          source);
  strcpy(mcsh.parse_state.name,   name);
  strcpy(module->name,            name);
  mcsh.parse_state.status = MCSH_PARSE_START;
  mcsh_thing* thing = malloc_checked(sizeof(mcsh_thing));

  thing->type = MCSH_THING_MODULE;
  thing->module = module;
  thing->data.module = module;
  thing->module = module;
  mcsh.parse_state.target = thing;
  mcsh.parse_state.logger = logger;

  LOG(MCSH_LOG_PARSE, MCSH_DEBUG, "preprocess: '%s'", code);
  mcsh_script_preprocess(code);
  LOG(MCSH_LOG_PARSE, MCSH_DEBUG, "code: '%s'", code);
  mcsh_script_source_set(code);

  // Call to bison parser:
  mcsh_script_parse();

  if (mcsh_log_check(&module->vm->logger, MCSH_LOG_PARSE, MCSH_TRACE))
    mcsh_node_print(mcsh.parse_state.output, 0);

  mcsh_node_to_module(module, NULL, mcsh.parse_state.output);

  mcsh_script_clean();

  if (mcsh.parse_state.status != MCSH_PARSE_OK)
  {
    printf("mcsh: parse failed!\n");
    return false;
  }
  return true;
}

static void node_to_stmts(mcsh_module* module, mcsh_thing* parent,
                          mcsh_node* node,
                          mcsh_stmts* stmts,
                          bool* added);

bool
mcsh_source_parse(const char* source,
                  char* code,
                  mcsh_module* module,
                  mcsh_stmts* stmts)
{
  mcsh_log(&module->vm->logger, MCSH_LOG_PARSE, MCSH_DEBUG,
           "module_parse: %s", source);
  strcpy(mcsh.parse_state.source, source);

  mcsh_script_preprocess(code);

  mcsh_script_source_set(code);

  // Call to bison parser:
  mcsh_script_parse();

  if (mcsh_log_check(&module->vm->logger, MCSH_LOG_PARSE, MCSH_FATAL))
    mcsh_node_print(mcsh.parse_state.output, 0);

  bool added = false;
  node_to_stmts(module, NULL, mcsh.parse_state.output, stmts, &added);

  mcsh_script_clean();

  if (mcsh.parse_state.status != MCSH_PARSE_OK)
  {
    printf("mcsh: source parse  failed!\n");
    return false;
  }
  return true;
}

static inline mcsh_thing*
mcsh_thing_token_new_string(mcsh_module* module, const char* token)
{
  mcsh_thing* thing = malloc_checked(sizeof(mcsh_thing));
  thing->type = MCSH_THING_TOKEN;
  thing->data.token = malloc_checked(sizeof(mcsh_token));
  thing->data.token->text = strdup(token);
  thing->data.token->quoted = false;
  thing->data.token->doc = NULL;
  thing->module = module;
  return thing;
}

static inline mcsh_thing*
mcsh_thing_token_new_int(mcsh_module* module, int64_t i)
{
  char buf[24];
  snprintf(buf, sizeof(buf), "%"PRId64, i);
  return mcsh_thing_token_new_string(module, buf);
}

static inline mcsh_thing*
mcsh_thing_block_new(mcsh_module* module, mcsh_thing* parent,
                           int line)
{
  mcsh_block* block = malloc_checked(sizeof(mcsh_block));
  block->id = parse_id();
  block->line = line;
  list_array_init(&block->stmts.stmts, 2);
  mcsh_thing* thing = malloc_checked(sizeof(mcsh_thing));
  thing->type = MCSH_THING_BLOCK;
  thing->data.block = block;
  thing->parent = parent;
  thing->module = module;
  return thing;
}

static inline mcsh_thing*
mcsh_thing_subcmd_new(mcsh_module* module, mcsh_thing* parent,
                            UNUSED int line)
{
  mcsh_subcmd* subcmd = malloc_checked(sizeof(mcsh_subcmd));
  /* subcmd->id = parse_id(); */
  /* subcmd->line = line; */
  list_array_init(&subcmd->stmts.stmts, 2);
  mcsh_thing* thing = malloc_checked(sizeof(mcsh_thing));
  thing->type = MCSH_THING_SUBCMD;
  thing->data.subcmd = subcmd;
  thing->parent = parent;
  thing->module = module;
  return thing;
}

static inline mcsh_thing*
mcsh_thing_subfun_new(mcsh_module* module, mcsh_thing* parent,
                            UNUSED int line)
{
  mcsh_subfun* subfun = malloc_checked(sizeof(mcsh_subfun));
  /* subfun->id = parse_id(); */
  /* subfun->line = line; */
  list_array_init(&subfun->stmts.stmts, 2);
  mcsh_thing* thing = malloc_checked(sizeof(mcsh_thing));
  thing->type = MCSH_THING_SUBFUN;
  thing->data.subfun = subfun;
  thing->parent = parent;
  thing->module = module;
  return thing;
}

static inline mcsh_stmt*
mcsh_stmt_new(mcsh_module* module, mcsh_thing* parent,
                    int line)
{
  mcsh_stmt* stmt = malloc_checked(sizeof(mcsh_stmt));
  mcsh_stmt_init(stmt, module, parent, line);
  return stmt;
}

// static bool mcsh_add_stmt(mcsh_stmt* stmt);

/* void */
/* mcsh_stmt_end2() */
/* { */
/*   char text[64]; */
/*   thing_str(mcsh.parse_state.target, text); */
/*   printf("stmt_end() in: %s\n", text); */
/*   if (mcsh.parse_state.target->type == MCSH_THING_STMT  || */
/*       mcsh.parse_state.target->type == MCSH_THING_BLOCK || */
/*       mcsh.parse_state.target->type == MCSH_THING_SUBFUN) */
/*   { */
/*     if (mcsh.parse_state.target->type == MCSH_THING_STMT) */
/*     { */
/*       mcsh_thing* tgt = mcsh.parse_state.target; */
/*       mcsh_stmt* stmt = tgt->data.stmt; */
/*       thing_str(mcsh.parse_state.target, text); */
/*       printf("parse target is stmt: %s\n", text); */
/*       mcsh.parse_state.target = tgt->parent; */
/*       printf("line: %i\n", __LINE__); */
/*       thing_str(mcsh.parse_state.target, text); */
/*       printf("parse target is now: %s\n", text); */
/*       mcsh_add_stmt(stmt); */
/*       free(tgt); // Free the old parse_target */
/*     } */
/*     else if (mcsh.parse_state.target->type == MCSH_THING_BLOCK) */
/*     { */
/*       // Empty stmt */
/*       /\* mcsh_thing* parent = mcsh.parse_state.target->parent; *\/ */
/*       /\* if (parent == NULL) *\/ */
/*       /\*   printf("parent is NULL\n"); *\/ */
/*       /\* mcsh.parse_state.target = parent; *\/ */
/*       printf("empty stmt in block\n"); */
/*     } */
/*     else */
/*       valgrind_fail(); */
/*   } */
/*   else if (mcsh.parse_state.target->type == MCSH_THING_MODULE) */
/*   { */
/*     printf("mcsh_stmt_end() MODULE ...\n"); */
/*   } */
/*   else valgrind_assert(false); */
/* } */

/*
static bool
mcsh_add_stmt(mcsh_stmt* stmt)
{
  bool result = false;
  if (mcsh.parse_state.target->type == MCSH_THING_MODULE)
  {
    mcsh_module* module = mcsh.parse_state.target->module;
    list_array_add(&module->stmts.stmts, stmt);
  }
  else if (mcsh.parse_state.target->type == MCSH_THING_BLOCK)
  {
    mcsh_block* block = mcsh.parse_state.target->data.block;
    list_array_add(&block->stmts.stmts, stmt);
  }
  else if (mcsh.parse_state.target->type == MCSH_THING_SUBFUN)
  {
    mcsh_subfun* subfun = mcsh.parse_state.target->data.subfun;
    list_array_add(&subfun->stmts.stmts, stmt);
  }
  else valgrind_fail();
  return result;
}
*/

void
mcsh_block_start()
{
  int line = mcsh_script_get_lineno();
  // Start a new block
  mcsh_thing* parent = mcsh.parse_state.target;
  mcsh_thing* thing =
    mcsh_thing_block_new(parent->module, parent, line);
  char text[64];
  thing_str(thing, text);
  printf("block_start(): %s\n", text);
  mcsh.parse_state.target = thing;
}

void mcsh_block_end2()
{
  char text[64];
  mcsh_thing* this = mcsh.parse_state.target;
  thing_str(this, text);
  printf("block_end(): %s\n", text);
  // mcsh_block* this = tgt->data.block;

  mcsh_thing* parent = mcsh.parse_state.target->parent;
  thing_str(parent, text);
  printf("parent: %s\n", text);
  if (parent->type == MCSH_THING_STMT)
  {
    mcsh_stmt* stmt = parent->data.stmt;
    list_array_add(&stmt->things, this);
    /* mcsh_block* block = mcsh.parse_target->data.block; */
    /* list_array_add(&block->stmts.stmts, stmt); */
    mcsh.parse_state.target = parent;
  }
  else
  {
    printf("attempt to put a block at beginning of statement!\n");
    fflush(stdout);
    exit(1);
    // valgrind_fail();
  }
}

void
mcsh_subfun_start()
{
  mcsh_subfun* subfun = malloc_checked(sizeof(mcsh_subfun));
  mcsh_thing* thing = malloc_checked(sizeof(mcsh_thing));
  thing->type = MCSH_THING_SUBFUN;
  thing->data.subfun = subfun;
  list_array_add(&terms_in, thing);
}

void
mcsh_module_end()
{
  assert(mcsh.parse_state.target->type == MCSH_THING_MODULE);
  /* printf("mcsh_module_end() ... stmts=%zi\n", */
  /*        mcsh.parse_state.target->module->stmts.stmts.size); */
}

static void hp_tag(mcsh_vm* vm, buffer* line, const char** start,
                   mcsh_status* status);

/* ---- The parse tree for MCHP text.  Parsing reads the whole input first:
   a <?if ?> block becomes a node whose children are its then- and else-
   branches, so nested blocks are nodes inside nodes.  Only the chosen
   branch is evaluated. ---- */

typedef enum { HP_TEXT, HP_TAG, HP_IF, HP_FOREACH, HP_WHILE } hp_kind;

typedef struct hp_node_s hp_node;
struct hp_node_s
{
  hp_kind kind;
  // TEXT: the text.  TAG: the tag, starting at its '<'.  IF: the condition.
  const char* start;
  size_t length;
  list_array then_nodes;   // IF only
  list_array else_nodes;   // IF only
  char* name;              // FOREACH: the loop variable
};

// How a block of text ended: the input, or a <?else?> or <?end?> tag
typedef enum { HP_EOT, HP_ELSE, HP_END } hp_term;

static hp_node*
hp_node_create(hp_kind kind, const char* start, size_t length)
{
  hp_node* n = malloc_checked(sizeof(*n));
  n->kind  = kind;
  n->start = start;
  n->length = length;
  n->name = NULL;
  if (kind == HP_IF || kind == HP_FOREACH || kind == HP_WHILE)
    list_array_init(&n->then_nodes, 4);
  if (kind == HP_IF)
    list_array_init(&n->else_nodes, 4);
  return n;
}

static void
hp_free_nodes(list_array* nodes)
{
  for (size_t i = 0; i < nodes->size; i++)
  {
    hp_node* n = nodes->data[i];
    if (n->kind == HP_IF || n->kind == HP_FOREACH || n->kind == HP_WHILE)
      hp_free_nodes(&n->then_nodes);
    if (n->kind == HP_IF)
      hp_free_nodes(&n->else_nodes);
    free(n->name);
    free(n);
  }
  list_array_finalize(nodes);
}

/** The '>' that closes the <? tag starting at p, or NULL */
static const char*
hp_tag_close(const char* p)
{
  const char* e = strstr(p, "?>");
  return e == NULL ? NULL : e + 1;
}

/** The name in a <? tag: p is just after "<?" */
static void
hp_tag_name(const char* p, char* name, size_t size)
{
  size_t n = 0;
  if (*p == '=')
    name[n++] = *p;
  else
    while (isalpha((unsigned char) p[n]) && n < size - 1)
    {
      name[n] = p[n];
      n++;
    }
  name[n] = '\0';
}

/** Parse text at *pos into nodes, up to the end of the input or a <?else?>
    or <?end?> tag (which is consumed).  An error is raised in status. */
static hp_term
hp_parse_block(const char** pos, list_array* nodes, mcsh_status* status)
{
  while (**pos != '\0' && status->code == MCSH_OK)
  {
    const char* p = *pos;
    bool tag = p[0] == '<' && (p[1] == '?' || p[1] == '$' || p[1] == '!');
    if (! tag)
    {
      // A run of text, up to the next possible tag
      const char* q = p + 1;
      while (*q != '\0' && ! (q[0] == '<' && (q[1] == '?' || q[1] == '$' || q[1] == '!')))
        q++;
      list_array_add(nodes, hp_node_create(HP_TEXT, p, q - p));
      *pos = q;
      continue;
    }
    if (p[1] == '$' || p[1] == '!')
    {
      // <$EXPR> and <! CMD >: end at the first '>'
      const char* close = strchr(p, '>');
      if (close == NULL)
      {
        list_array_add(nodes, hp_node_create(HP_TEXT, p, 1));
        *pos = p + 1;
        continue;
      }
      list_array_add(nodes, hp_node_create(HP_TAG, p, 0));
      *pos = close + 1;
      continue;
    }
    // <? ... ?>
    const char* close = hp_tag_close(p);
    if (close == NULL)
    {
      list_array_add(nodes, hp_node_create(HP_TEXT, p, 1));
      *pos = p + 1;
      continue;
    }
    char name[32];
    hp_tag_name(p + 2, name, sizeof(name));
    if (strcmp(name, "if") == 0)
    {
      hp_node* n = hp_node_create(HP_IF, p + 4, (close - 1) - (p + 4));
      *pos = close + 1;
      hp_term t = hp_parse_block(pos, &n->then_nodes, status);
      if (status->code != MCSH_OK)
        return HP_EOT;
      if (t == HP_EOT)
      {
        mcsh_raise(status, NULL, 0, "mchp.if",
                   "MCHP directive <?if ...?> has no <?end?>");
        return HP_EOT;
      }
      if (t == HP_ELSE)
      {
        t = hp_parse_block(pos, &n->else_nodes, status);
        if (status->code != MCSH_OK)
          return HP_EOT;
        if (t != HP_END)
        {
          mcsh_raise(status, NULL, 0, "mchp.if",
                     "MCHP directive <?else?> has no <?end?>");
          return HP_EOT;
        }
      }
      list_array_add(nodes, n);
      continue;
    }
    if (strcmp(name, "foreach") == 0 || strcmp(name, "while") == 0)
    {
      // <?foreach NAME in EXPR ?> or <?while EXPR ?>, then a body
      bool loop_foreach = strcmp(name, "foreach") == 0;
      const char* s = p + 2 + strlen(name);
      char var[64] = "";
      if (loop_foreach)
      {
        while (*s == ' ' || *s == '\t')
          s++;
        size_t k = 0;
        while ((isalnum((unsigned char) *s) || *s == '_') &&
               k < sizeof(var) - 1)
          var[k++] = *s++;
        while (*s == ' ' || *s == '\t')
          s++;
        if (k == 0 || strncmp(s, "in", 2) != 0 || ! isspace((unsigned char) s[2]))
        {
          mcsh_raise(status, NULL, 0, "mchp.foreach",
                     "MCHP directive <?foreach ...?> must be <?foreach NAME in EXPR ?>");
          return HP_EOT;
        }
        s += 2;
      }
      size_t length = close - 1 > s ? (size_t) (close - 1 - s) : 0;
      hp_node* n = hp_node_create(loop_foreach ? HP_FOREACH : HP_WHILE,
                                  s, length);
      if (loop_foreach)
        n->name = strdup(var);
      list_array_add(nodes, n);
      *pos = close + 1;
      hp_term t = hp_parse_block(pos, &n->then_nodes, status);
      if (status->code != MCSH_OK)
        return HP_EOT;
      if (t == HP_EOT)
      {
        mcsh_raise(status, NULL, 0, "mchp.loop",
                   "MCHP directive <?%s ...?> has no <?end?>", name);
        return HP_EOT;
      }
      if (t == HP_ELSE)
      {
        mcsh_raise(status, NULL, 0, "mchp.loop",
                   "<?else?> is not allowed in <?%s ...?>", name);
        return HP_EOT;
      }
      continue;
    }
    if (strcmp(name, "else") == 0)
    {
      *pos = close + 1;
      return HP_ELSE;
    }
    if (strcmp(name, "end") == 0 || (name[0] == '\0' && p[2] == '>'))
    {
      *pos = close + 1;
      return HP_END;
    }
    list_array_add(nodes, hp_node_create(HP_TAG, p, 0));
    *pos = close + 1;
  }
  return HP_EOT;
}

/** Copy n bytes of text into a new string */
static char*
hp_copy(const char* text, size_t n)
{
  char* copy = malloc(n + 1);
  memcpy(copy, text, n);
  copy[n] = '\0';
  return copy;
}

/** Evaluate MCSH code (statements, as in a <?if ?> tag) and return its
    value, or NULL with status set on an exception. */
static mcsh_value*
hp_value(mcsh_vm* vm, const char* code, mcsh_status* status)
{
  mcsh_stmts stmts;
  mcsh_stmts_init(&stmts);
  mcsh_source_parse("(mchp)", (char*) code, vm->main, &stmts);
  mcsh_value* value = NULL;
  int saved = vm->main->instruction;
  vm->main->instruction = 0;
  mcsh_stmts_execute(vm->main, &stmts, &value, status);
  vm->main->instruction = saved;
  return status->code == MCSH_OK ? value : NULL;
}

/** Evaluate an MCSH condition from an <?if ?> or <?while ?> tag.  Its value
    must be a bool or an int. */
static bool
hp_test(mcsh_vm* vm, const char* code, bool* result, mcsh_status* status)
{
  mcsh_value* value = hp_value(vm, code, status);
  if (status->code != MCSH_OK)
    return false;
  int64_t truth = 0;
  if (value == NULL || ! mcsh_value_integer(value, &truth))
  {
    mcsh_raise(status, NULL, 0, "mchp.if",
               "<?if ...?> or <?while ...?> condition must be a bool");
    return false;
  }
  *result = truth != 0;
  return true;
}

/** Output the nodes, evaluating tags and the chosen branch of each if.
    Stops at the first exception. */
static void
hp_eval(mcsh_vm* vm, list_array* nodes, buffer* line, mcsh_status* status)
{
  for (size_t i = 0; i < nodes->size && status->code == MCSH_OK; i++)
  {
    hp_node* n = nodes->data[i];
    switch (n->kind)
    {
      case HP_TEXT:
        for (size_t j = 0; j < n->length; j++)
        {
          if (n->start[j] == '\n')
          {
            puts(line->data);
            buffer_reset(line);
          }
          else
            buffer_catc(line, n->start[j]);
        }
        break;
      case HP_TAG:
      {
        const char* t = n->start;
        hp_tag(vm, line, &t, status);
        break;
      }
      case HP_FOREACH:
      {
        char* code = hp_copy(n->start, n->length);
        mcsh_value* list = hp_value(vm, code, status);
        free(code);
        if (status->code != MCSH_OK)
          break;
        if (list == NULL || list->type != MCSH_VALUE_LIST)
        {
          mcsh_raise(status, NULL, 0, "mchp.foreach",
                     "<?foreach ...?> needs a list");
          break;
        }
        for (size_t j = 0; j < list->list->size; j++)
        {
          mcsh_value* item = list_array_get(list->list, j);
          mcsh_value_grab(&vm->logger, item);
          mcsh_set_value(vm->main, n->name, item, status);
          if (status->code != MCSH_OK)
            break;
          hp_eval(vm, &n->then_nodes, line, status);
          if (status->code != MCSH_OK)
            break;
        }
        break;
      }
      case HP_WHILE:
      {
        while (status->code == MCSH_OK)
        {
          char* code = hp_copy(n->start, n->length);
          bool truth = false;
          bool ok = hp_test(vm, code, &truth, status);
          free(code);
          if (! ok || ! truth)
            break;
          hp_eval(vm, &n->then_nodes, line, status);
        }
        break;
      }
      case HP_IF:
      {
        char* code = malloc(n->length + 1);
        memcpy(code, n->start, n->length);
        code[n->length] = '\0';
        bool truth = false;
        bool ok = hp_test(vm, code, &truth, status);
        free(code);
        if (ok)
          hp_eval(vm, truth ? &n->then_nodes : &n->else_nodes,
                  line, status);
        break;
      }
    }
  }
}

/** Process MCHP text: parse all of it, then output it.  Nothing is output
    if the text does not parse. */
void
mcsh_hp(mcsh_vm* vm, const char* text, mcsh_status* status)
{
  status->code = MCSH_OK;
  list_array nodes;
  list_array_init(&nodes, 16);
  const char* p = text;
  hp_term t = hp_parse_block(&p, &nodes, status);
  if (status->code == MCSH_OK && t == HP_ELSE)
    mcsh_raise(status, NULL, 0, "mchp.if",
               "MCHP directive <?else?> has no <?if ...?>");
  if (status->code == MCSH_OK && t == HP_END)
    mcsh_raise(status, NULL, 0, "mchp.if",
               "MCHP directive <?end?> has no <?if ...?>");
  if (status->code != MCSH_OK)
    printf("ERROR: %s\n", status->exception->text);
  else
  {
    buffer line;
    buffer_init(&line, 128);
    hp_eval(vm, &nodes, &line, status);
    // An exception ends the output: its message comes last, in place of the
    // rest of the text.  Text before it, with no final newline, is output.
    if (status->code == MCSH_EXCEPTION)
    {
      buffer_cat(&line, "ERROR: ");
      buffer_cat(&line, status->exception->text);
    }
    if (line.length > 0)
      puts(line.data);
    buffer_finalize(&line);
  }
  hp_free_nodes(&nodes);
}

static void hp_variable(mcsh_vm* vm, buffer* line,
                        const char** start);

/** A <? tag that is not code: a directive name from the spec that is not
    implemented yet is copied unchanged; any other name is an error, which
    is put in the output in place of the whole tag. */
static void
hp_unknown(const char** start, mcsh_status* status)
{
  static const char* known[] =
    { NULL };
  const char* p = *start + 2;   // after "<?"
  char name[32];
  size_t n = 0;
  if (*p == '=')
    name[n++] = *p;
  else
    while (isalpha((unsigned char) p[n]) && n < sizeof(name) - 1)
    {
      name[n] = p[n];
      n++;
    }
  name[n] = '\0';
  const char* end = strstr(*start, "?>");
  if (end != NULL)
    *start = end + 1;   // at the closing '>', which mcsh_hp steps past
  for (int i = 0; known[i] != NULL; i++)
    if (strcmp(name, known[i]) == 0)
    {
      mcsh_raise(status, NULL, 0, "mchp.directive",
                 "MCHP directive <?%s...?> is not implemented yet.", name);
      return;
    }
  mcsh_raise(status, NULL, 0, "mchp.directive",
             "MCHP directive <?%s...?> is not recognized.", name);
}

/** <?code CODE ?> and <? CODE ?>: run CODE as MCSH code and put what it
    prints in place of the tag.  Other <? tags are copied unchanged. */
/** Process MCHP text from an included file, into the same output */
static void
hp_include_text(mcsh_vm* vm, buffer* line, const char* text,
                mcsh_status* status)
{
  list_array nodes;
  list_array_init(&nodes, 16);
  const char* p = text;
  hp_term t = hp_parse_block(&p, &nodes, status);
  if (status->code == MCSH_OK && t != HP_EOT)
    mcsh_raise(status, NULL, 0, "mchp.include",
               "included file has a <?else?> or <?end?> with no <?if?>");
  if (status->code == MCSH_OK)
    hp_eval(vm, &nodes, line, status);
  hp_free_nodes(&nodes);
}

/** <?include FILE ?>: the file is MCHP text, processed as the input is.
    Its comments and line continuations are handled the same way. */
static void
hp_include_file(mcsh_vm* vm, buffer* line, const char* file,
                bool process, mcsh_status* status)
{
  FILE* fp = fopen(file, "r");
  if (fp == NULL)
  {
    mcsh_raise(status, NULL, 0, "mchp.include",
               "cannot include '%s': %s", file, strerror(errno));
    return;
  }
  char* text = slurp_fp(fp);
  fclose(fp);
  if (text == NULL)
  {
    mcsh_raise(status, NULL, 0, "mchp.include",
               "cannot read '%s'", file);
    return;
  }
  if (process)
  {
    mcsh_script_preprocess(text);
    hp_include_text(vm, line, text, status);
  }
  else
  {
    // <?insert?>: the text is copied as it is
    for (const char* c = text; *c != '\0'; c++)
    {
      if (*c == '\n')
      {
        puts(line->data);
        buffer_reset(line);
      }
      else
        buffer_catc(line, *c);
    }
  }
  free(text);
}

/** A new string: prefix followed by the n bytes of text */
static char*
hp_text_with(const char* prefix, const char* text, size_t n)
{
  size_t m = strlen(prefix);
  char* result = malloc(m + n + 1);
  memcpy(result, prefix, m);
  memcpy(result + m, text, n);
  result[m + n] = '\0';
  return result;
}

/** Run MCSH code (statements) in a subshell and append what it prints */
static void
hp_run_code(mcsh_vm* vm, buffer* line, const char* code,
            mcsh_status* status)
{
  mcsh_stmts stmts;
  mcsh_stmts_init(&stmts);
  mcsh_source_parse("(mchp)", (char*) code, vm->main, &stmts);
  mcsh_value* result = NULL;
  // Run from the first statement; restore the module's resume point
  int saved = vm->main->instruction;
  vm->main->instruction = 0;
  mcsh_subcmd_capture(vm->main, &stmts, &result, status, NULL);
  vm->main->instruction = saved;
  if (result != NULL)
    mcsh_value_buffer(&vm->logger, result, line);
}

static void
hp_directive(mcsh_vm* vm, buffer* line, const char** start,
             mcsh_status* status)
{
  const char* p = *start + 2;   // after "<?"
  char name[32];
  hp_tag_name(p, name, sizeof(name));
  bool code_tag = strncmp(p, "code", 4) == 0 && (p[4] == ' ' || p[4] == '\t');
  const char* end = strstr(p, "?>");
  if (end == NULL)
  {
    buffer_catc(line, '<');
    return;
  }
  if (code_tag || *p == ' ' || *p == '\t')
  {
    // <?code CODE ?> and <? CODE ?>
    if (code_tag)
      p += 4;
    char* code = hp_copy(p, end - p);
    hp_run_code(vm, line, code, status);
    free(code);
  }
  else if (strcmp(name, "capture") == 0)
  {
    // <?capture CMD ?> is the same as <! CMD >
    const char* cmd = p + strlen(name);
    char* code = hp_text_with("! ", cmd, end - cmd);
    hp_run_code(vm, line, code, status);
    free(code);
  }
  else if (strcmp(name, "eval") == 0 || strcmp(name, "=") == 0)
  {
    // <?eval EXPR ?> and <?= EXPR ?>: insert the value of EXPR
    const char* expr = p + strlen(name);
    char* code = hp_copy(expr, end - expr);
    mcsh_value* value = hp_value(vm, code, status);
    free(code);
    if (status->code == MCSH_OK && value != NULL)
      mcsh_value_buffer(&vm->logger, value, line);
  }
  else if (strcmp(name, "include") == 0 || strcmp(name, "insert") == 0)
  {
    // <?include FILE ?> or <?include $FILE ?>: the file name, or the
    // variable that holds it
    const char* arg = p + strlen(name);
    char* spec = hp_copy(arg, end - arg);
    const char* first = spec;
    while (*first == ' ' || *first == '\t')
      first++;
    size_t length = strlen(first);
    while (length > 0 && (first[length - 1] == ' ' || first[length - 1] == '\t'))
      length--;
    char* file = hp_copy(first, length);
    free(spec);
    if (file[0] == '$')
    {
      char* code = hp_text_with("$ ", file, length);
      mcsh_value* value = hp_value(vm, code, status);
      free(code);
      if (status->code == MCSH_OK && value != NULL)
      {
        buffer name_text;
        buffer_init(&name_text, 64);
        mcsh_value_buffer(&vm->logger, value, &name_text);
        free(file);
        file = hp_copy(name_text.data, strlen(name_text.data));
        buffer_finalize(&name_text);
      }
    }
    if (status->code == MCSH_OK)
      hp_include_file(vm, line, file, strcmp(name, "include") == 0,
                      status);
    free(file);
  }
  else
  {
    hp_unknown(start, status);
    return;
  }
  *start = end + 1;   // at the closing '>', which mcsh_hp steps past
}


/** <! CMD >: run CMD as the ! builtin does, and insert what it prints */
static void
hp_bang(mcsh_vm* vm, buffer* line, const char** start, mcsh_status* status)
{
  const char* close = strchr(*start, '>');
  if (close == NULL)
  {
    buffer_catc(line, '<');
    return;
  }
  char* code = hp_text_with("! ", *start + 2, close - (*start + 2));
  hp_run_code(vm, line, code, status);
  free(code);
  *start = close;   // at the closing '>', which mcsh_hp steps past
}

static void
hp_tag(mcsh_vm* vm, buffer* line, const char** start,
       mcsh_status* status)
{
  const char* p = *start;
  switch (*(p+1))
  {
    case '$':
      hp_variable(vm, line, start);
      break;
    case '?':
      hp_directive(vm, line, start, status);
      break;
    case '!':
      hp_bang(vm, line, start, status);
      break;
    default:
      buffer_catc(line, '<');
      break;
  }
}

static void
hp_variable(mcsh_vm* vm, buffer* line, const char** start)
{
  buffer code;
  buffer_init(&code, 128);
  const char* p = *start;
  p++;
  bool done = false;
  while (!done)
  {
    switch (*p)
    {
      case '>':
        *start = p;
        done = true;
        break;
      default:
        buffer_catc(&code, *p);
        break;
    }
    p++;
  }
  mcsh_value* result;
  mcsh_status status;
  mcsh_token_to_value(&vm->logger,
                      vm->stack.current,
                      code.data,
                      false, true,
                      (void*) &result,
                      &status);
  char t[1024];
  mcsh_to_string(&vm->logger, t, 1024, result);
  // result belongs to the variable (or is an unowned temporary): not freed here
  buffer_cat(line, t);
}

mcsh_value*
mcsh_value_new_string(const char* s)
{
  mcsh_value* value = malloc_checked(sizeof(mcsh_value));
  mcsh_value_init_string(value, strdup(s));
  return value;
}

mcsh_value*
mcsh_value_new_stringv(const char* fmt, ...)
{
  mcsh_value* value = malloc_checked(sizeof(mcsh_value));
  char* t;
  va_list ap;
  va_start(ap, fmt);
  int n = vasprintf(&t, fmt, ap);
  valgrind_assert(n >= 0);
  va_end(ap);
  mcsh_value_init_string(value, t);
  return value;
}

mcsh_value*
mcsh_value_new_string_null()
{
  mcsh_value* result = malloc(sizeof(mcsh_value));
  mcsh_value_init_string(result, NULL);
  return result;
}

mcsh_value*
mcsh_value_new_null()
{
  mcsh_value* result = malloc(sizeof(mcsh_value));
  mcsh_value_init_null(result);
  return result;
}

mcsh_value*
mcsh_value_new_link(mcsh_value* target)
{
  mcsh_value* result = malloc(sizeof(mcsh_value));
  mcsh_value_init(result);
  result->type = MCSH_VALUE_LINK;
  result->link = target;
  result->refs = 1;
  return result;
}

mcsh_value*
mcsh_value_new_int(int64_t i)
{
  mcsh_value* result = malloc(sizeof(mcsh_value));
  mcsh_value_init_int(result, i);
  return result;
}

mcsh_value*
mcsh_value_new_bool(bool b)
{
  mcsh_value* result = malloc(sizeof(mcsh_value));
  mcsh_value_init_bool(result, b);
  return result;
}

mcsh_value*
mcsh_value_new_float(double f)
{
  mcsh_value* result = malloc(sizeof(mcsh_value));
  mcsh_value_init_float(result, f);
  return result;
}

mcsh_value*
mcsh_value_new_list_sized(mcsh_vm* vm, size_t size)
{
  mcsh_value* value = malloc(sizeof(mcsh_value));
  mcsh_value_init_list_sized(value, size);
  mcsh_log(&vm->logger, MCSH_LOG_DATA, MCSH_DEBUG,
             "value new L: %p size=%zi", value, size);
  return value;
}

mcsh_value*
mcsh_value_new_list(mcsh_vm* vm)
{
  return mcsh_value_new_list_sized(vm, 4);
}

static inline void mcsh_list_add(mcsh_value* list, mcsh_value* value);

mcsh_value*
mcsh_value_new_list_charppc(mcsh_vm* vm, int argc, char** argv)
{
  mcsh_value* result =
    mcsh_value_new_list_sized(vm, argc);
  for (int i = 0; i < argc; i++)
  {
    mcsh_value* value = mcsh_value_new_string(argv[i]);
    mcsh_list_add(result, value);
    mcsh_value_grab(&vm->logger, value);
  }
  return result;
}

mcsh_value*
mcsh_value_new_table(mcsh_vm* vm, size_t size)
{
  mcsh_log(&vm->logger, MCSH_LOG_DATA, MCSH_DEBUG,
           "value new table: size=%zi", size);
  mcsh_value* result = malloc(sizeof(mcsh_value));
  mcsh_value_init_table(result, size);
  return result;
}

mcsh_value*
mcsh_value_new_module(mcsh_vm* vm, mcsh_module* module)
{
  mcsh_log(&vm->logger, MCSH_LOG_DATA, MCSH_DEBUG,
           "value new module");
  mcsh_value* result = malloc(sizeof(mcsh_value));
  mcsh_value_init_module(result, module);
  return result;
}

static mcsh_value*
mcsh_value_new_block(mcsh_block* block)
{
  mcsh_value* result = malloc_checked(sizeof(mcsh_value));
  result->type  = MCSH_VALUE_BLOCK;
  result->block = block;
  result->refs  = 0;
  return result;
}

mcsh_value*
mcsh_value_new_activation(mcsh_activation* activation)
{
  mcsh_value* result = malloc_checked(sizeof(mcsh_value));
  result->activation = activation;
  result->type = MCSH_VALUE_ACTIVATION;
  result->refs = 0;
  return result;
}

mcsh_value*
mcsh_value_clone(mcsh_value* value)
{
  mcsh_value* result = malloc_checked(sizeof(mcsh_value));
  result->type = value->type;
  result->string = strdup(value->string);
  return result;
}

/**
   Like mcsh_to_string() but includes internals like
   pointer, ref count, type, value, etc.
*/
void
mcsh_value_debug(mcsh_value* value)
{
  // TODO:
  /*   double number; */
  /*   struct table* table; */
  /*   mcsh_block* block; */
  /*   mcsh_function* function; */
  /*   mcsh_module* module; */
  /*   mcsh_value* link; */
  /*   mcsh_activation* activation; */
  #define VALUE_DEBUG_MAX 64
  char t[VALUE_DEBUG_MAX];
  mcsh_value_type_name(value->type, t);
  char v[VALUE_DEBUG_MAX];
  switch (value->type)
  {
    case MCSH_VALUE_STRING:
      snprintf(v, VALUE_DEBUG_MAX-1, "'%s'", value->string);
      break;
    case MCSH_VALUE_INT:
      sprintf(v, "%"PRId64, value->integer);
      break;
    case MCSH_VALUE_LIST:
      sprintf(v, "[%zu]", list_array_size(value->list));
      break;
    case MCSH_VALUE_TABLE:
      sprintf(v, "[%i]", mcsh_table_size(value));
      break;
    default:
      strcpy(v, "OTHER");
  }

  printf("value: %p [%i] %s=%s\n", value, value->refs, t, v);
}

void
mcsh_value_grab(mcsh_logger* logger, mcsh_value* value)
{
  valgrind_assert(value != NULL);
  // Log before attempting to access:
  LOG(MCSH_LOG_MEM, MCSH_INFO, "grab: %p %i", value, value->refs+1);
  value->refs++;
}

void
mcsh_value_drop(mcsh_logger* logger, mcsh_value* value)
{
  valgrind_assert_msg(value != NULL, "drop(): value == NULL!");
  valgrind_assert_msg(value->refs > 0,
                      "drop(): value %p refs == %i",
                      value, value->refs);
  value->refs--;
  LOG(MCSH_LOG_MEM, MCSH_INFO, "drop: %p %i", value, value->refs);
  /* if (value->refs == 0) */
  /*   mcsh_value_free(logger, value); */
}

void
mcsh_value_assign(mcsh_value* target, mcsh_value* value)
{
  // TODO: Free old data
  switch (value->type)
  {
    case MCSH_VALUE_NULL:
      target->link = &mcsh_null;
      break;
    case MCSH_VALUE_STRING:
        target->string = strdup(value->string);
      break;
    case MCSH_VALUE_INT:
      target->type = MCSH_VALUE_INT;
      target->integer = value->integer;
      break;
    case MCSH_VALUE_BOOL:
      target->integer = value->integer;
      break;
    case MCSH_VALUE_FLOAT:
      target->number = value->number;
      break;
    case MCSH_VALUE_LIST:
      assert(false);
      break;
    case MCSH_VALUE_TABLE:
      assert(false);
      break;
    case MCSH_VALUE_BLOCK:
      assert(false);
      break;
    case MCSH_VALUE_FUNCTION:
      assert(false);
      break;
    case MCSH_VALUE_MODULE:
      assert(false);
      break;
    case MCSH_VALUE_LINK:
      assert(false);
      break;
    case MCSH_VALUE_ACTIVATION:
      assert(false);
      break;
    case MCSH_VALUE_ANY:
      // A real value cannot have type ANY
      assert(false);
      break;
  }
  target->type = value->type;
}

static inline void
mcsh_list_add(mcsh_value* list, mcsh_value* value)
{
  assert(list->type == MCSH_VALUE_LIST);
  list_array_add(list->list, value);
}

void
mcsh_table_add(mcsh_logger* logger,
               mcsh_value* table, mcsh_value* key, mcsh_value* value)
{
  assert(table->type == MCSH_VALUE_TABLE);
  const int max = 4096;
  char k[max];
  mcsh_to_string(logger, k, max, key);
  table_add(table->table, k, value);
}

int
mcsh_table_size(mcsh_value* table)
{
  assert(table->type == MCSH_VALUE_TABLE);
  return table_size(table->table);
}

static mcsh_function* mcsh_function_new(mcsh_module* module,
                                        mcsh_fn_type type,
                                        const char* name,
                                        mcsh_block* arglist,
                                        mcsh_block* code,
                                        mcsh_status* status);

mcsh_value*
mcsh_value_new_function(mcsh_module* module,
                        mcsh_fn_type type,
                        const char* name,
                        mcsh_block* arglist,
                        mcsh_block* code,
                        mcsh_status* status)
{
  mcsh_value* value = malloc_checked(sizeof(mcsh_value));
  mcsh_value_init(value);
  value->type       = MCSH_VALUE_FUNCTION;
  value->function   = mcsh_function_new(module,
                                        type, name, arglist,
                                        code,
                                        status);
  return value;
}

static mcsh_function*
mcsh_function_new(mcsh_module* module,
                  mcsh_fn_type type,
                  const char* name, mcsh_block* sgtokens,
                  mcsh_block* code,
                  mcsh_status* status)
{
  mcsh_function* result = malloc_checked(sizeof(*result));
  result->type = type;
  result->name = strdup(name);
  result->doc  = NULL;

  mcsh_signature_parse_block(module, &result->signature, sgtokens,
                             status);
  // On a signature syntax error, later slots are left uninitialized; do
  // not print or use the signature -- let the exception propagate.
  if (status->code != MCSH_OK)
    return result;

  result->block = code;
  return result;
}

static inline void slot_init(mcsh_slot* slot,
                             char* name, mcsh_value* dflt,
                             mcsh_value_type type, bool flag);

/** Used for unit test cases */
void
mcsh_signature_init(mcsh_signature* sg, uint16_t count,
                    char** names, mcsh_value** dflts,
                    bool extras)
{
  sg->count = count;
  sg->slots = malloc_checked(count * sizeof(mcsh_slot));
  for (uint16_t i = 0; i < count; i++)
  {
    mcsh_slot* slot = &sg->slots[i];
    slot_init(slot, names[i], dflts[i], MCSH_VALUE_ANY, false);
  }
  sg->extras    = extras;
  sg->rest      = NULL;
  sg->rest_type = MCSH_VALUE_ANY;
}

static inline void
slot_init(mcsh_slot* slot,
          char* name, mcsh_value* dflt, mcsh_value_type type, bool flag)
{
  slot->name  = strdup_checked(name);
  slot->dflt  = dflt;
  slot->type  = type;
  slot->flag  = flag;
  slot->doc   = NULL;
  if (slot->dflt != NULL)
    mcsh_value_grab(NULL, slot->dflt);
}

bool
sg_parse_thing(mcsh_module* module,
               mcsh_signature* signature,
               size_t i, mcsh_thing* thing,
               mcsh_status* status);

bool
sg_parse_string(mcsh_module* module,
                mcsh_signature* signature,
                size_t i, const char* text,
                const char* dflt_text,
                mcsh_status* status);

static char*
sg_thing_text(mcsh_thing* thing)
{
  valgrind_assert(thing->type == MCSH_THING_TOKEN);
  return thing->data.token->text;
}

/** True if a signature token declares a rest parameter: NAME...,
    NAME:TYPE... or ... by itself. */
static bool
sg_is_rest(const char* text)
{
  size_t n = strlen(text);
  return n >= 3 && strcmp(text + n - 3, "...") == 0;
}

/** Parse the rest-parameter token text into signature->rest and
    signature->rest_type, and allow extra arguments.
    May RAISE mcsh.syntax_error: the caller must PROPAGATE. */
static bool
sg_parse_rest(mcsh_signature* signature, const char* text,
              mcsh_status* status)
{
  char* t = alloca(strlen(text) + 1);
  strcpy(t, text);
  t[strlen(t) - 3] = '\0';  // remove the "..."
  signature->extras    = true;
  signature->rest      = NULL;
  signature->rest_type = MCSH_VALUE_ANY;
  if (t[0] == '\0') return true;  // anonymous: just ...
  RAISE_IF(t[0] == '-', status, NULL, 0, "mcsh.syntax_error",
           "rest parameter cannot be a flag: '%s'", text);
  char* colon = strchr(t, ':');
  if (colon != NULL)
  {
    *colon = '\0';
    RAISE_IF(t[0] == '\0' || colon[1] == '\0',
             status, NULL, 0, "mcsh.syntax_error",
             "rest parameter needs NAME:TYPE...: '%s'", text);
    RAISE_IF(!mcsh_value_type_code(colon + 1, &signature->rest_type),
             status, NULL, 0, "mcsh.syntax_error",
             "unknown type in signature: '%s'", text);
  }
  signature->rest = strdup_checked(t);
  return true;
}

/** RAISE if name_text declares a rest parameter in a position where
    it is not allowed: not last, or with a default. */
static void
sg_reject_rest(const char* name_text, bool has_default,
               mcsh_status* status)
{
  if (!sg_is_rest(name_text)) return;
  if (has_default)
    mcsh_raise(status, NULL, 0, "mcsh.syntax_error",
               "rest parameter cannot have a default: '%s'",
               name_text);
  else
    mcsh_raise(status, NULL, 0, "mcsh.syntax_error",
               "rest parameter must be the last parameter: '%s'",
               name_text);
}

/** RAISE if the rest parameter has the same name as another parameter */
static void
sg_check_rest_duplicate(mcsh_signature* sg, mcsh_status* status)
{
  if (sg->rest == NULL) return;
  for (uint16_t j = 0; j < sg->count; j++)
    if (strcmp(sg->slots[j].name, sg->rest) == 0)
    {
      mcsh_raise(status, NULL, 0, "mcsh.syntax_error",
                 "rest parameter repeats a parameter name: '%s'",
                 sg->rest);
      return;
    }
}

/** The documentation of a signature word, or NULL */
static inline char*
sg_thing_doc(mcsh_thing* thing)
{
  if (thing->type != MCSH_THING_TOKEN)
    return NULL;
  return thing->data.token->doc;
}

bool
mcsh_signature_parse_block(mcsh_module* module,
                           mcsh_signature* signature,
                           mcsh_block* sgtokens,
                           mcsh_status* status)
/** Parse a function's signature block { x y:int z=3 rest... } */
{
  mcsh_logger* logger = &module->vm->logger;
  signature->extras    = false;
  signature->rest      = NULL;
  signature->rest_type = MCSH_VALUE_ANY;
  signature->description = NULL;
  if (sgtokens->stmts.stmts.size == 0)
  {
    signature->count = 0;
    signature->slots = NULL;
    return true;
  }
  // A signature may span lines: each line is a statement, so gather the
  // words of all of them in order.
  list_array flat;
  list_array_init(&flat, 16);
  for (size_t s = 0; s < sgtokens->stmts.stmts.size; s++)
  {
    mcsh_stmt* stmt = sgtokens->stmts.stmts.data[s];
    for (size_t i = 0; i < list_array_size(&stmt->things); i++)
      list_array_add(&flat, stmt->things.data[i]);
  }
  list_array* T = &flat;
  size_t N = list_array_size(T);

  // A default written as 'name:type=value' reaches us (via pair_to_stmt)
  // as three consecutive things: a "=" marker, the name(:type), and the
  // default value.  Count the entries by collapsing each such triple
  // into one, and remember where the last entry starts.
  size_t count = 0;
  size_t last  = 0;
  for (size_t i = 0; i < N; )
  {
    last = i;
    if (strcmp(sg_thing_text(T->data[i]), "=") == 0)
      i += 3;
    else
      i += 1;
    count++;
  }

  // A rest parameter (NAME... or ...) is the last entry, without a
  // default.  It is not a slot.
  char* last_text = sg_thing_text(T->data[last]);
  bool has_rest = strcmp(last_text, "=") != 0 && sg_is_rest(last_text);
  if (has_rest) count--;

  signature->count = count;
  signature->slots =
    count > 0 ? malloc_checked(count * sizeof(mcsh_slot)) : NULL;

  size_t slot = 0;
  for (size_t i = 0; i < N; )
  {
    char* text = sg_thing_text(T->data[i]);
    if (strcmp(text, "=") == 0)
    {
      valgrind_assert_msg(i + 2 < N,
                          "malformed default in signature");
      char* name_text = sg_thing_text(T->data[i+1]);
      char* dflt_text = sg_thing_text(T->data[i+2]);
      sg_reject_rest(name_text, true, status);
      PROPAGATE(status);
      bool rc = sg_parse_string(module, signature, slot,
                                name_text, dflt_text, status);
      CHECK0(rc);
      PROPAGATE(status);
      char* doc = sg_thing_doc(T->data[i+2]);
      if (doc == NULL)
        doc = sg_thing_doc(T->data[i+1]);
      if (doc != NULL)
        signature->slots[slot].doc = strdup_checked(doc);
      i += 3;
      slot++;
    }
    else if (has_rest && i == last)
    {
      sg_parse_rest(signature, text, status);
      PROPAGATE(status);
      i += 1;
    }
    else
    {
      sg_reject_rest(text, false, status);
      PROPAGATE(status);
      bool rc = sg_parse_string(module, signature, slot,
                                text, NULL, status);
      CHECK0(rc);
      PROPAGATE(status);
      char* doc = sg_thing_doc(T->data[i]);
      if (doc != NULL)
        signature->slots[slot].doc = strdup_checked(doc);
      i += 1;
      slot++;
    }
  }

  sg_check_rest_duplicate(signature, status);
  PROPAGATE(status);

  list_array_finalize(&flat);
  LOG(MCSH_LOG_PARSE, MCSH_DEBUG, "signature_parse: %zu", count);
  return true;
}

bool
mcsh_signature_parse_values(mcsh_module* module,
                            mcsh_signature* signature,
                            list_array* values,
                            mcsh_status* status)
{
  mcsh_logger* logger = &module->vm->logger;

  size_t N = list_array_size(values);

  signature->extras    = false;
  signature->rest      = NULL;
  signature->rest_type = MCSH_VALUE_ANY;
  signature->description = NULL;
  if (N == 0)
  {
    signature->count = 0;
    signature->slots = NULL;
    return true;
  }

  // Stringify every token once so we can scan for "=" default markers,
  // just as mcsh_signature_parse_block() does for a function's { } block.
  char** texts = malloc_checked(N * sizeof(char*));
  for (size_t i = 0; i < N; i++)
  {
    char b[1024];
    mcsh_to_string(logger, b, 1024, values->data[i]);
    texts[i] = strdup_checked(b);
  }

  // A default written name=value reaches us (via pair_to_stmt) as three
  // tokens: "=", name, value.  Count the entries by collapsing each
  // such triple into one, and remember where the last entry starts.
  size_t count = 0;
  size_t last  = 0;
  for (size_t i = 0; i < N; )
  {
    last = i;
    if (strcmp(texts[i], "=") == 0) i += 3; else i += 1;
    count++;
  }

  // A rest parameter (NAME... or ...) is the last entry, without a
  // default.  It is not a slot.
  bool has_rest =
    strcmp(texts[last], "=") != 0 && sg_is_rest(texts[last]);
  if (has_rest) count--;

  signature->count = count;
  signature->slots =
    count > 0 ? malloc_checked(count * sizeof(mcsh_slot)) : NULL;

  size_t slot = 0;
  bool ok = true;
  for (size_t i = 0; i < N && ok; )
  {
    if (strcmp(texts[i], "=") == 0)
    {
      valgrind_assert_msg(i + 2 < N, "malformed default in signature");
      sg_reject_rest(texts[i+1], true, status);
      if (status->code != MCSH_OK) break;
      ok = sg_parse_string(module, signature, slot,
                           texts[i+1], texts[i+2], status);
      i += 3;
      slot++;
    }
    else if (has_rest && i == last)
    {
      ok = sg_parse_rest(signature, texts[i], status);
      i += 1;
    }
    else
    {
      sg_reject_rest(texts[i], false, status);
      if (status->code != MCSH_OK) break;
      ok = sg_parse_string(module, signature, slot,
                           texts[i], NULL, status);
      i += 1;
      slot++;
    }
    if (status->code != MCSH_OK) break;
  }
  if (ok && status->code == MCSH_OK)
    sg_check_rest_duplicate(signature, status);

  for (size_t i = 0; i < N; i++) free(texts[i]);
  free(texts);
  CHECK0(ok);
  PROPAGATE(status);

  LOG(MCSH_LOG_PARSE, MCSH_DEBUG, "signature_parse_values: %zu", count);
  return true;
}

bool
sg_parse_thing(mcsh_module* module,
               mcsh_signature* signature,
               size_t i, mcsh_thing* thing,
               mcsh_status* status)
{
  char* text = thing->data.token->text;
  bool rc = sg_parse_string(module, signature, i, text, NULL, status);
  return rc;
}

bool
sg_parse_string(mcsh_module* module,
                mcsh_signature* signature,
                size_t i, const char* text,
                const char* dflt_text,
                mcsh_status* status)
{
  mcsh_logger* logger = &module->vm->logger;
  char* t = alloca(strlen(text) + 1);
  strcpy(t, text);
  mcsh_value* dflt = NULL;
  mcsh_value_type type = MCSH_VALUE_ANY;

  // A leading '-' marks a flag slot (e.g. -v or -o=out).  Strip it; the
  // slot name is the remainder.
  bool flag = false;
  if (t[0] == '-')
  {
    flag = true;
    t++;
  }

  char* c1 = strchr(t, ':');
  if (c1 != NULL)
  {
    // t is our writable copy, so the cast is safe; c2 is written
    // below.
    char* c2 = (char*) mcsh_strchrnul(c1+1, ':');

    // A default must be written with '=', not a second ':'.
    if (*c2 != '\0')
      RAISE(status, NULL, 0, "mcsh.syntax_error",
            "signature default must use '=', not ':': '%s'", text);

    // Get type: name:type .  'bool' resolves to MCSH_VALUE_BOOL here.
    if (c2 > c1 + 1)
    {
      *c2 = '\0';
      RAISE_IF(!mcsh_value_type_code(c1 + 1, &type),
               status, NULL, 0, "mcsh.syntax_error",
               "unknown type in signature: '%s'", text);
    }
    *c1 = '\0';
  }

  // -h is reserved: signature prints the help screen when it is given
  RAISE_IF(flag && strcmp(t, "h") == 0, status, NULL, 0,
           "mcsh.syntax_error",
           "-h is reserved for help: '%s'", text);

  // A flag with neither a type nor a default is a bool flag: -v alone.
  // -v: (a colon with no type) takes any type, and -o=out has a default.
  if (flag && c1 == NULL && dflt_text == NULL)
    type = MCSH_VALUE_BOOL;

  // Equals-form default: name=value or name:type=value.  This arrives as
  // a separate token and overrides any colon-form default above.
  if (dflt_text != NULL)
  {
    bool rc = mcsh_token_to_value(&module->vm->logger,
                                  module->vm->stack.current, dflt_text,
                                  false, true,
                                  &dflt, status);
    CHECK0(rc);
  }

  // A bool flag is presence-only, so when absent it is false: it never
  // needs an explicit default (-n:bool is the same as -n:bool=false).
  if (flag && type == MCSH_VALUE_BOOL && dflt == NULL)
    dflt = mcsh_value_new_bool(false);

  LOG(MCSH_LOG_PARSE, MCSH_DEBUG, "signature name: '%s' type=%i flag=%i", t, type, flag);
  slot_init(&signature->slots[i], t, dflt, type, flag);
  return true;
}

#define MAX_SIGNATURE 1024
void
mcsh_signature_print(mcsh_signature* sg)
{
  printf("signature (%u):\n", sg->count);
  char t[MAX_SIGNATURE];
  for (uint16_t i = 0; i < sg->count; i++)
  {
    printf("%s", sg->slots[i].name);
    if (sg->slots[i].dflt != NULL)
    {
      mcsh_to_string(NULL, t, MAX_SIGNATURE,
                     sg->slots[i].dflt);
      printf("=%s", t);
    }
    printf(" ");
  }
  if (sg->extras)
  {
    if (sg->rest != NULL) printf("%s", sg->rest);
    printf("...");
  }
  printf("\n");
}

void
mcsh_signature_finalize(mcsh_signature* sg)
{
  for (uint16_t i = 0; i < sg->count; i++)
  {
    free(sg->slots[i].name);
    free(sg->slots[i].doc);
    if (sg->slots[i].dflt != NULL)
      mcsh_value_drop(NULL, sg->slots[i].dflt);
  }
  free(sg->slots);
  free(sg->rest);
  free(sg->description);
}

bool mcsh_stmts_execute(mcsh_module* module, mcsh_stmts* stmts,
                        mcsh_value** output, mcsh_status* status);

bool
mcsh_module_execute(mcsh_module* module,
                    mcsh_value** output,
                    mcsh_status* status)
{
  mcsh_logger* logger = &module->vm->logger;
  // module->vm->logger.show_pid = true;
  LOG(MCSH_LOG_EVAL, MCSH_DEBUG,
      "mcsh_module_execute() %i ...", module->instruction);
  bool rc = mcsh_stmts_execute(module, &module->stmts,
                               output, status);
  CHECK(rc, "module_execute: failed!");
  if (status->code == MCSH_EXCEPTION)
    LOG(MCSH_LOG_EVAL, MCSH_DEBUG,
        "mcsh_module_execute() %i: exception!", module->instruction);

  // valgrind_assert(status->code != MCSH_EXIT);

  LOG(MCSH_LOG_EVAL, MCSH_DEBUG, "mcsh_module_execute(): %p code: %i", status,  status->code);
  return true;
}

static bool mcsh_stmt_execute(mcsh_module* module, mcsh_stmt* stmt,
                              mcsh_value** output,
                              mcsh_status* status);

bool
mcsh_stmts_execute(mcsh_module* module, mcsh_stmts* stmts,
                   mcsh_value** output, mcsh_status* status)
{
  bool rc;
  mcsh_logger* logger = &module->vm->logger;
  LOG(MCSH_LOG_EVAL, MCSH_DEBUG,
      "mcsh_stmts_execute() stmts=%zi output=%p @%i...",
      stmts->stmts.size, output, module->instruction);
  size_t i;
  for (i = module->instruction; i+1 < stmts->stmts.size; i++)
  {
    LOG(MCSH_LOG_EVAL, MCSH_DEBUG, "execute: stmt: %zi: ...", i);
    // Need tmp- non-last statements (macros) may MCSH_RETURN
    mcsh_value* tmp = NULL;
    rc = mcsh_stmt_execute(module, stmts->stmts.data[i],
                           &tmp, status);
    CHECK(rc, "stmts_execute: stmt failed1: %zi\n", i);
    switch (status->code)
    {
      case MCSH_BREAK:
      case MCSH_CONTINUE:
      {
        return true;
      }
      case MCSH_RETURN:
      {
        LOG(MCSH_LOG_EVAL, MCSH_DEBUG, "execute: trigger: RETURN");
        *output = tmp;
        return true;
      }
      case MCSH_EXIT:
      {
        LOG(MCSH_LOG_EVAL, MCSH_DEBUG, "execute: trigger: EXIT");
        return true;
      }
      case MCSH_EXCEPTION:
      {
        return true;
      }
      default: ; // continue to next statement
    }
  }
  if (i < stmts->stmts.size)
  {
    LOG(MCSH_LOG_EVAL, MCSH_TRACE, "execute: stmt-last: %zi: ...", i);
    rc = mcsh_stmt_execute(module, stmts->stmts.data[i],
                           output, status);
    // valgrind_assert_msg(rc, "stmt failed2");
    CHECK(rc, "stmts_execute last: stmt failed2:  %zi", i);
    switch (status->code)
    {
      case MCSH_BREAK:
      case MCSH_CONTINUE:
      case MCSH_RETURN:
        return true;
      case MCSH_EXIT:
        // printf("execute: stmt exited!\n");
        return true;
      case MCSH_EXCEPTION:
        return true;
      default:
        ;
    }

    // printf("execute: output %p %p\n", output, *output);
    if (output == NULL)
    {
      ;
      // printf("execute: stmt-out: output==NULL\n");
      // return false;
    }
    else if (*output == NULL)  // Statement did not return a value - OK
    {

      fail("execute: stmt-out: *output==NULL\n");
      // return false;
    }
    else if (*output != NULL)
    {
      // printf("output: %p\n", *output);
      // printf("output type: %i\n", (*output)->type);
      if ((*output)->type == MCSH_VALUE_STRING)
      {
        // printf("execute: stmt-out: '%s'\n", (*output)->string);
      }
      else
      {
        // printf("execute: stmt-out: non-string\n");
      }
    }
  }
  // printf("mcsh_stmts_execute() OK.\n");
  return true;
}

static bool add_word_split(list_array* args, mcsh_value* value);

static char** token_docs(mcsh_stmt* stmt, size_t nvalues);

static bool do_token(mcsh_logger* logger, mcsh_module* module,
                     mcsh_thing* token, bool glob, list_array* values,
                     mcsh_status* status);

static inline bool is_keyword(const char* t);

static bool do_keyword(mcsh_logger* logger, mcsh_module* module,
                       const char* command,
                       list_array* values, mcsh_value** output,
                       mcsh_status* status);

static bool mcsh_value_call(mcsh_module* module,
                            mcsh_value* f, list_array* A,
                            mcsh_value** output, mcsh_status* status);

static bool
mcsh_stmt_execute(mcsh_module* module, mcsh_stmt* stmt,
                  mcsh_value** output, mcsh_status* status)
{
  mcsh_logger* logger = &module->vm->logger;
  status->code = MCSH_OK;  // default
  if (stmt->things.size == 0)
  {
    printf("stmt_execute(): empty\n");
    maybe_assign(output, &mcsh_null);
    return true;
  }
  mcsh_thing* thing = stmt->things.data[0];
  if (thing->type == MCSH_THING_BLOCK)
  {
    valgrind_fail_msg("received block as command!\n");
    maybe_assign(output, &mcsh_null);
    return true;
  }

  // Array of mcsh_value*
  list_array values;
  list_array_init(&values, stmt->things.size);
  // A statement whose first word is an unquoted $ (calc mode) is not
  // glob expanded, so that operators such as * are passed through.
  bool glob = true;
  {
    mcsh_thing* first = stmt->things.data[0];
    if (first->type == MCSH_THING_TOKEN &&
        ! first->data.token->quoted &&
        strcmp(first->data.token->text, "$") == 0)
      glob = false;
  }
  for (size_t i = 0; i < stmt->things.size; i++)
  {
    mcsh_thing* token = stmt->things.data[i];
    // printf("token type: %i\n", token->type);
    do_token(logger, module, token, glob, &values, status);
    if (status->code == MCSH_EXCEPTION)
      return true;
  }

  mcsh_value* command_value = values.data[0];
  // A bool command name, as in "true", is used as its text
  if (command_value->type == MCSH_VALUE_BOOL)
    command_value = mcsh_value_new_string(
      command_value->integer ? "true" : "false");
  if (command_value->type != MCSH_VALUE_STRING)
  {
    char t[1024];
    mcsh_to_string(logger, t, 1024, command_value);
    RAISE(status, NULL, 0, "mcsh.invalid_command",
          "command not a string: '%s'", t);
  }

  mcsh_value* f; // used if function
  bool rc;

  char* command = command_value->string;
  LOG(MCSH_LOG_CONTROL, MCSH_INFO,  "command: %s",  command);
  LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "argc:    %zi", values.size);

  if (is_keyword(command))
  {
    do_keyword(logger, module, command, &values, output, status);
  }
  else if (mcsh_stack_search(logger, module->vm->stack.current,
                             command, &f) &&
           // A builtin such as ? wins over a variable of the same name
           // that is not a function (e.g. the activation ?)
           (f->type == MCSH_VALUE_FUNCTION || !mcsh_builtins_has(command)))
    // table_search(&module->vm->globals, command, (void*) &f)
  {
    char t[64];
    mcsh_to_string(logger, t, 64, f);
    // printf("found: %p '%s'\n", f, t);
    rc = mcsh_value_call(module, f, &values, output, status);
    CHECK(rc, "value_call failed.");
  }
  else if (mcsh_builtins_has(command))
  {
    LOG(MCSH_LOG_CONTROL, MCSH_INFO,  "builtin execute: %s", command);
    char** docs = token_docs(stmt, values.size);
    mcsh_builtins_execute(module, &values, docs, output, status);
    free(docs);
    LOG(MCSH_LOG_CONTROL, MCSH_INFO,  "builtin done: %s", command);
    LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "builtin code: %i", status->code);
  }
  else
  {
    // Not a function, builtin or keyword: run it as a program, as the !
    // builtin does (so "ls" works like "! ls").  The argument list is the
    // same, with "!" in front.
    LOG(MCSH_LOG_CONTROL, MCSH_INFO,
        "run as program: '%s'", command);
    if (! mcsh_find_program(command))
    {
      mcsh_raise(status, NULL, 0, "mcsh.exception.unknown_command",
                 "unknown command: '%s' in %s %s:%i",
                 command, stmt->module->name,
                 stmt->module->source, stmt->line);
      return true;
    }
    mcsh_value* bang = mcsh_value_new_string("!");
    list_array A;
    list_array_init(&A, values.size + 1);
    list_array_add(&A, bang);
    for (size_t i = 0; i < values.size; i++)
      list_array_add(&A, values.data[i]);
    mcsh_builtins_execute(module, &A, NULL, output, status);
    list_array_finalize(&A);
  }

  // Need to start ref counting.
  // This fails when passing value for builtin 'set'
  // list_array_demolish_callback(&values, mcsh_value_free_void);
  return true;
}

static bool mcsh_do_if(mcsh_module* module, list_array* args,
                       mcsh_value** output, mcsh_status* status);
static bool mcsh_do_loop(mcsh_module* module, list_array* args,
                         mcsh_value** output, mcsh_status* status);
static bool mcsh_do_foreach(mcsh_module* module, list_array* args,
                            mcsh_value** output, mcsh_status* status);
static bool mcsh_do_for(mcsh_module* module, list_array* args,
                        mcsh_value** output, mcsh_status* status);
static bool mcsh_do_try(mcsh_module* module, list_array* args,
                        mcsh_value** output, mcsh_status* status);
static bool mcsh_do_repeat(mcsh_module* module, list_array* args,
                           mcsh_value** output, mcsh_status* status);

static void build_keywords(char* keyword_string);

#define KEYWORD_TOTAL 1024

static char* keyword_list[] =
  {
    "if",
    "do",
    "loop",
    "for",
    "foreach",
    "repeat",
    "return",
    "try",
    NULL
  };

static inline bool
is_keyword(const char* command)
{
  static bool built_keywords = false;
  static char keyword_string[KEYWORD_TOTAL];
  char t[128];
  t[0] = ' ';
  strcpy(&t[1], command);
  strcat(t, " ");
  if (!built_keywords)
  {
    build_keywords(&keyword_string[0]);
    built_keywords = true;
    // printf("keyword_string: '%s'\n", keyword_string);
  }
  bool result = (strstr(keyword_string, t) != NULL);
  return result;
}

/** True if name is a keyword (e.g. if, loop, foreach) */
bool
mcsh_is_keyword(const char* name)
{
  return is_keyword(name);
}

static void
build_keywords(char* keyword_string)
{
  char* p = keyword_string;
  bzero(p, KEYWORD_TOTAL);
  int i = 0;
  size_t space = KEYWORD_TOTAL;
  *p = ' ';
  p++;
  char* q;
  while (true)
  {
    q = p;
    if (keyword_list[i] == NULL) break;
    append(p, keyword_list[i], space);
    space -= (p - q);
    append(p, " ", space);
    space -= 1;
    i++;
  }
  append(p, " ", space);
}

static bool
do_keyword(mcsh_logger* logger, mcsh_module* module,
           const char* command,
           list_array* values, mcsh_value** output,
           mcsh_status* status)
{
  bool rc;
  if (strcmp(command, "if") == 0)
  {
    mcsh_do_if(module, values, output, status);
  }
  else if (strcmp(command, "loop") == 0)
  {
    rc = mcsh_do_loop(module, values, output, status);
    CHECK(rc, "execute(): do_loop failed!");
    LOG(MCSH_LOG_CONTROL, MCSH_DEBUG,
        "do_loop returned: *output=%p\n", *output);
  }
  else if (strcmp(command, "foreach") == 0)
  {
    mcsh_do_foreach(module, values, output, status);
  }
  else if (strcmp(command, "for") == 0)
  {
    mcsh_do_for(module, values, output, status);
  }
  else if (strcmp(command, "repeat") == 0)
  {
    mcsh_do_repeat(module, values, output, status);
    printf("do_repeat returned: *output=%p\n", *output);
  }
  else if (strcmp(command, "try") == 0)
  {
    mcsh_do_try(module, values, output, status);
  }
  else if (strcmp(command, "return") == 0)
  {
    CHECK(values->size == 2, "return must have 1 argument!");
    *output = values->data[1];
    status->code = MCSH_RETURN;
  }
  return true;
}

static void bad_token(mcsh_logger* logger, mcsh_thing* token);

static bool
do_token(mcsh_logger* logger, mcsh_module* module,
         mcsh_thing* token, bool glob, list_array* values,
         mcsh_status* status)
{
  // Only the TOKEN case sets rc; the others report through status.
  bool rc = true;
  mcsh_value* value;
  mcsh_stmts* stmts;
  switch (token->type)
  {
    case MCSH_THING_TOKEN:
      // printf("convert: '%s'\n", token->data.token->text);
      {
        // %N is the pid of background job N, if there is such a job
        int64_t pid;
        if (! token->data.token->quoted &&
            mcsh_job_word(module->vm, token->data.token->text, &pid))
        {
          value = mcsh_value_new_int(pid);
          list_array_add(values, value);
          break;
        }
      }
      rc = mcsh_token_to_value(logger,
                               module->vm->stack.current,
                               token->data.token->text,
                               token->data.token->quoted, glob,
                               (void*) &value,
                               status);
      CHECK(rc, "could not convert token to string: '%s'",
            token->data.token->text);
      if (value->word_split)
        add_word_split(values, value);
      else
        list_array_add(values, value);
      break;
    case MCSH_THING_BLOCK:
      value = mcsh_value_new_block(token->data.block);
      list_array_add(values, value);
      break;
    case MCSH_THING_SUBCMD:
      LOG(MCSH_LOG_EVAL, MCSH_DEBUG,
               "subcmd execute...\n");
      stmts = &token->data.subcmd->stmts;
      mcsh_subcmd_capture(module, stmts, &value, status, NULL);
      // printf("value: %p\n", value);
      list_array_add(values, value);
      // printf("subcmd execute: '%s'\n", value->string);
      break;
    case MCSH_THING_SUBFUN:
      LOG(MCSH_LOG_EVAL, MCSH_INFO, "subfun execute...");
      stmts = &token->data.subfun->stmts;
      {
        size_t saved = module->instruction;
        module->instruction = 0;
        mcsh_stmts_execute(module, stmts, &value, status);
        module->instruction = saved;
      }
      if (status->code == MCSH_EXCEPTION)
      {
        LOG(MCSH_LOG_EVAL, MCSH_INFO, "subfun: exception!");
        return true;
      }
      LOG(MCSH_LOG_EVAL, MCSH_DEBUG, "subfun value: %p", value);
      list_array_add(values, value);
      if (value->type == MCSH_VALUE_STRING)
      {
        LOG(MCSH_LOG_EVAL, MCSH_TRACE,
            "subfun string: '%s'", value->string);
      }
      else
      {
        LOG(MCSH_LOG_EVAL, MCSH_TRACE,
            "subfun result: non-string");
      }
      LOG(MCSH_LOG_EVAL, MCSH_DEBUG, "subfun execute done.");
      break;
    default:
      bad_token(logger, token);
      break;
  }
  return rc;
}

static void
bad_token(mcsh_logger* logger, mcsh_thing* token)
{
  char thing_type[64];
  thing_str(token, thing_type);
  LOG(MCSH_LOG_CONTROL, MCSH_WARN,
      "bad token in stmt: type=%s\n", thing_type);
  valgrind_fail();
}

static bool add_word_split_list(list_array* args, mcsh_value* value);

static bool
add_word_split(list_array* args, mcsh_value* value)
/** Add value to args as separate words: each element of a list (from
    a glob, or from $*) becomes its own argument. */
{
  switch (value->type)
  {
    case MCSH_VALUE_STRING:
      fail("TODO word split string");
      break;
    case MCSH_VALUE_LIST:
      add_word_split_list(args, value);
      break;
    default:
      list_array_add(args, value);
      break;
  }
  return true;
}

static bool
add_word_split_list(list_array* args, mcsh_value* value)
{
  for (size_t i = 0; i < value->list->size; i++)
  {
    list_array_add(args, value->list->data[i]);
    // printf("add\n");
  }
  return true;
}

bool
raise_va(mcsh_status* status, const char* source, int line,
         const char* tag, const char* fmt, va_list ap)
{
  CHECK(tag != NULL,     "tag is NULL!");
  CHECK(strlen(tag) > 0, "tag is empty!");
  status->code = MCSH_EXCEPTION;
  status->exception = malloc_checked(sizeof(mcsh_exception));
  status->exception->source = strdup_null_checked(source);
  status->exception->line   = line;
  status->exception->tag    = strdup(tag);
  status->exception->cause  = NULL;
  size_t n = vasprintf(&status->exception->text, fmt, ap);
  va_end(ap);
  valgrind_assert(n > 0);
  return true;
}

bool
mcsh_raise(mcsh_status* status, const char* source, int line,
           const char* tag, const char* fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  bool rc = raise_va(status, source, line, tag, fmt, ap);
  va_end(ap);
  CHECK0(rc);
  return true;
}

bool
mcsh_raise0(mcsh_status* status,
           const char* tag, const char* fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  bool rc = raise_va(status, NULL, 0, tag, fmt, ap);
  va_end(ap);
  CHECK0(rc);
  return true;
}

void
mcsh_exception_free(mcsh_exception* exception)
{
  if (exception->cause != NULL)
    mcsh_exception_free(exception->cause);
  free(exception->tag);
  free(exception->text);
  free(exception);
}

void
mcsh_exception_reset(mcsh_status* status)
{
  mcsh_exception_free(status->exception);
  status->exception = NULL;
  status->code      = MCSH_OK;
}

bool
mcsh_stack_search(mcsh_logger* logger,
                  mcsh_entry* entry, const char* name,
                  mcsh_value** result)
{
  LOG(MCSH_LOG_DATA, MCSH_DEBUG,
      "stack_search(): %zi:%zi start:  '%s'",
      entry->depth, entry->id, name);

  bool modules_only = false;
  char type_name[64];
  while (true)
  {
    if (modules_only)
      if (entry->type != MCSH_ENTRY_MODULE)
        goto loop;
    if (strmap_search(&entry->vars, name, (void**) result))
    {
      /* printf("stack_search(): %"PRId64":%"PRIu64" found:  '%s'\n", */
      /*        entry->depth, entry->id, name); */
      goto found;
    }
    if (entry->type == MCSH_ENTRY_MODULE)
    {
      if (strmap_search(&entry->module->vars, name, (void**) result))
      {
        printf("stack_search(): %"PRId64":%"PRIu64" found:  '%s'\n",
               entry->depth, entry->id, name);
        goto found;
      }
    }
    if (entry->type == MCSH_ENTRY_FRAME)
      // This is a stack frame (not a scope) -
      // now we can only search within modules
      modules_only = true;
    loop:
    if (entry->parent == NULL)
      break;
    entry = entry->parent;
  }
  // not found yet
  mcsh_vm* vm = entry->stack->vm;
  if (table_search(&vm->globals, name, (void**) result))
    goto found;

  if (mcsh_data_env(vm, name, result))
    goto found;

  if (mcsh_data_special(vm, name, result))
    goto found;

  // not found
  return false;

  found:
  // printf("stack variable is type: %s\n", );
  mcsh_value_type_name((*result)->type, type_name);
  // printf("stack variable is type: %s\n", type_name);
  return true;
}

bool
mcsh_do_if(mcsh_module* module, list_array* args,
           mcsh_value** output, mcsh_status* status)
{
  mcsh_logger* logger = &module->vm->logger;
  LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "do_if [%zi] ...", args->size);

  unsigned int counter = 0;
  // Normally, we have a condition to check -
  //           on "or"/"else", we have no condition
  bool condition_or = false;
  while (true)
  {
    // printf("counter: %i\n", counter);
    mcsh_value* condition;
    int64_t condition_result;
    mcsh_value* keyword = args->data[counter++];
    char t[64];
    mcsh_to_string(logger, t, 64, keyword);
    valgrind_assert(keyword->type == MCSH_VALUE_STRING);

    if (strcmp(keyword->string, "or") == 0)  // or else
    {
      condition_or = true;
      condition_result = 1;
    }
    else
    {
      valgrind_assert(strcmp(keyword->string, "if") == 0);
      condition = args->data[counter++];
      valgrind_assert_msg(condition->type == MCSH_VALUE_BLOCK,
                        "if condition must be a block!");
    }

    // printf("condition_or: %i\n", condition_or);

    mcsh_value* body = args->data[counter];
    valgrind_assert_msg(body->type == MCSH_VALUE_BLOCK,
                        "if body must be a block!");

    if (!condition_or)
    {
      mcsh_value* value_condition;
      mcsh_stmts_execute(module, &condition->block->stmts,
                         &value_condition, status);
      if (status->code == MCSH_EXCEPTION)
      {
        LOG(MCSH_LOG_CONTROL, MCSH_TRACE, "do_if: exception in condition");
        return true;
      }
      mcsh_value_integer(value_condition, &condition_result);
      LOG(MCSH_LOG_CONTROL, MCSH_TRACE, "condition: %"PRId64,
          condition_result);
    }
    if (condition_result)
    {
      LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "condition true");

      mcsh_value* value_body;
      mcsh_stmts_execute(module, &body->block->stmts,
                         &value_body, status);
      if (status->code == MCSH_EXCEPTION)
      {
        LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "do_if: exception in body");
        return true;
      }
      if (output != NULL) *output = value_body;
      break;
    }
    else
    {
      counter++;
      if (output != NULL)
        *output = &mcsh_null;
    }
    if (counter >= args->size)
    {
      LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "if exhausted.");
      break;
    }
  }
  return true;
}

static bool loop_while_until(mcsh_value* token, bool* positive,
                             mcsh_status* status);

static bool
mcsh_do_loop(mcsh_module* module, list_array* args,
              mcsh_value** output, UNUSED mcsh_status* status)
{
  unsigned int counter = 1;
  mcsh_value* value_condition;
  mcsh_value* body;
  mcsh_value* value_result = &mcsh_null;
  mcsh_value* condition_top = NULL;
  mcsh_value* condition_end = NULL;
  // "while" -> positive , "until" -> negative
  bool positive_top, positive_end = false;

  mcsh_logger* logger = &module->vm->logger;
  LOG(MCSH_LOG_CONTROL, MCSH_INFO, "mcsh_do_loop()");

  mcsh_value* v = args->data[counter];

  char t[64];
  int rc;

  if (v->type == MCSH_VALUE_STRING)
  {
    if (! loop_while_until(v, &positive_top, status)) return true;
    counter++;
    condition_top = args->data[counter];
    counter++;
  }

  body = args->data[counter];
  valgrind_assert(body->type == MCSH_VALUE_BLOCK);

  if (counter < args->size - 1)
  {
    counter++;
    v = args->data[counter];
    valgrind_assert(v->type == MCSH_VALUE_STRING);
    if (! loop_while_until(v, &positive_end, status)) return true;
    counter++;
    condition_end = args->data[counter];
    valgrind_assert(condition_end->type == MCSH_VALUE_BLOCK);
  }

  int64_t condition_result;

  while (true)
  {
    if (condition_top != NULL)
    {
      mcsh_stmts_execute(module, &condition_top->block->stmts,
                         &value_condition, status);
      mcsh_value_integer(value_condition, &condition_result);
      if (!positive_top) condition_result = ! condition_result;
      if (!condition_result) break;
    }

    LOG(MCSH_LOG_CONTROL, MCSH_INFO, "loop body...");
    mcsh_stmts_execute(module, &body->block->stmts,
                       &value_result, status);
    bool loop_break = false;
    switch (status->code)
    {
      case MCSH_PROTO:
      {
        valgrind_fail_msg("found MCSH_PROTO");
        break;
      }
      case MCSH_BREAK:
      {
        LOG(MCSH_LOG_CONTROL, MCSH_INFO, "loop: caught break:");
        status->code = MCSH_OK;
        printf("break *output=%p\n", *output);
        loop_break = true;
        break;
      }
      case MCSH_CONTINUE:
      {
        LOG(MCSH_LOG_CONTROL, MCSH_INFO, "loop: caught continue:");
        // The remaining body stmts were already skipped by
        // mcsh_stmts_execute(): fall through to the end condition,
        // which must still be evaluated.
        status->code = MCSH_OK;
        break;
      }
      case MCSH_EXCEPTION:
      {
        LOG(MCSH_LOG_CONTROL, MCSH_INFO, "loop: exception...");
        LOG(MCSH_LOG_CONTROL, MCSH_INFO,
            "loop: %s", status->exception->tag);
        return true;
      }
      case MCSH_EXIT:
      case MCSH_RETURN:
      {
        mcsh_code_name(status->code, t);
        LOG(MCSH_LOG_CONTROL, MCSH_INFO, "loop: caught code: %s", t);
        return true;
      }
      case MCSH_OK:
        ;  // OK
    }
    if (loop_break) break;

    if (condition_end != NULL)
    {
      rc = mcsh_stmts_execute(module, &condition_end->block->stmts,
                              &value_condition, status);
      CHECK(rc, "do_loop(): stmt failed!");
      mcsh_value_integer(value_condition, &condition_result);
      if (!positive_end) condition_result = ! condition_result;
      if (!condition_result) break;
    }
  }
  LOG(MCSH_LOG_CONTROL, MCSH_INFO, "value_result: %p", value_result);
  maybe_assign(output, value_result);

  return true;
}

/**
   In TOKEN {condition_top} {body} TOKEN {condition_end}
   is TOKEN a "while" or "until",
   or an exception on error?
   @return True unless there is an exception
*/
static bool
loop_while_until(mcsh_value* token, bool* positive,
                 mcsh_status* status)
{
  if (strcmp(token->string, "while") == 0)
    *positive = true;
  else if (strcmp(token->string, "until") == 0)
    *positive = false;
  else
  {
    mcsh_raise(status, NULL, 0, "mcsh.exception.syntax",
               "bad loop keyword: '%s'", token->string);
    return false;
  }
  return true;
}

typedef struct
{
  bool loop_break  : 1;
  bool loop_return : 1;
} loop_result;

static inline loop_result loop_check(mcsh_logger* logger,
                                     mcsh_status* status);

static bool
mcsh_do_foreach(mcsh_module* module, list_array* args,
                mcsh_value** output, mcsh_status* status)
{
  mcsh_logger* logger = &module->vm->logger;
  valgrind_assert_msg(args->size == 4, "foreach needs 4 arguments!");
  mcsh_value* name = args->data[1];
  mcsh_value* list = args->data[2];
  mcsh_value* body = args->data[3];
  mcsh_value* value_result = NULL;
  LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "foreach start...");
  for (unsigned int i = 0; i < list->list->size; i++)
  {
    LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "foreach iteration: %u", i);
    mcsh_value* item = list->list->data[i];
    mcsh_set_value(module, name->string, item, status);

    mcsh_stmts_execute(module, &body->block->stmts,
                       &value_result, status);

    loop_result result = loop_check(logger, status);
    if (result.loop_break)  goto loop_done;
    if (result.loop_return) goto loop_done;
  }
  loop_done:
  LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "foreach done.");
  maybe_assign(output, value_result);
  return true;
}

static bool
mcsh_do_for(mcsh_module* module, list_array* args,
            mcsh_value** output, mcsh_status* status)
{
  mcsh_logger* logger = &module->vm->logger;
  valgrind_assert_msg(args->size == 5, "for needs 5 arguments!");
  // for { init } { test } { post } { body }
  mcsh_value* init = args->data[1];
  mcsh_value* test = args->data[2];
  mcsh_value* post = args->data[3];
  mcsh_value* body = args->data[4];
  mcsh_value* value_post, * value_result;
  LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "for: start...");
  mcsh_stmts_execute(module, &init->block->stmts,
                     &value_result, status);

  while (true)
  {
    LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "for: test...");
    mcsh_stmts_execute(module, &test->block->stmts,
                       &value_result, status);
    int64_t v;
    mcsh_value_integer(value_result, &v);
    if (v == 0) break;

    LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "for: iteration ...");
    mcsh_stmts_execute(module, &body->block->stmts,
                       &value_result, status);

    loop_result result = loop_check(logger, status);
    if (result.loop_break) break;

    mcsh_stmts_execute(module, &post->block->stmts,
                       &value_post, status);
  }
  LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "for: done.");
  maybe_assign(output, value_result);
  return true;
}

/** try BLOCK [catch BLOCK]: run the first block.  If it raises an
    exception, the exception is cleared and the catch block (if any)
    runs instead.  Without a catch block the exception is discarded.
    Return and exit are not exceptions and pass through. */
static bool
mcsh_do_try(mcsh_module* module, list_array* args,
            mcsh_value** output, mcsh_status* status)
{
  RAISE_IF(args->size != 2 && args->size != 4, status, NULL, 0,
           "mcsh.syntax_error",
           "try takes: try { ... } or try { ... } catch { ... }");
  mcsh_value* body = args->data[1];
  valgrind_assert_msg(body->type == MCSH_VALUE_BLOCK,
                      "try body must be a block!");
  mcsh_stmts_execute(module, &body->block->stmts, output, status);
  if (status->code != MCSH_EXCEPTION)
    return true;

  mcsh_exception_reset(status);
  if (args->size == 2)
  {
    maybe_assign(output, &mcsh_null);
    return true;
  }
  mcsh_value* keyword = args->data[2];
  RAISE_IF(keyword->type != MCSH_VALUE_STRING ||
           strcmp(keyword->string, "catch") != 0,
           status, NULL, 0, "mcsh.syntax_error",
           "expected 'catch' after try block");
  mcsh_value* handler = args->data[3];
  valgrind_assert_msg(handler->type == MCSH_VALUE_BLOCK,
                      "catch body must be a block!");
  mcsh_stmts_execute(module, &handler->block->stmts, output, status);
  return true;
}

static bool
mcsh_do_repeat(mcsh_module* module, list_array* args,
               mcsh_value** output, mcsh_status* status)
{
  mcsh_logger* logger = &module->vm->logger;
  int index = 1;
  mcsh_value* name;
  switch (args->size)
  {
    case 3:
      name = NULL;
      break;
    case 4:
      name = args->data[index++];
      break;
    default:
      valgrind_fail_msg("repeat needs 3 or 4 arguments!");
  }
  mcsh_value* stop = args->data[index++];
  mcsh_value* body = args->data[index++];

  int64_t s;
  mcsh_value_integer(stop, &s);

  mcsh_value* value_result;
  printf("repeat start...\n");
  for (unsigned int i = 0; i < s; i++)
  {
    printf("repeat iteration: %u\n", i);
    if (name != NULL)
    {
      mcsh_value* item = mcsh_value_new_int(i);
      mcsh_set_value(module, name->string, item, status);
      // TODO: check status
    }
    mcsh_stmts_execute(module, &body->block->stmts,
                       &value_result, status);
    printf("executed\n");
    loop_result result = loop_check(logger, status);
    if (result.loop_break)  break;
    if (result.loop_return) break;
  }
  maybe_assign(output, value_result);
  return true;
}

static inline loop_result
loop_check(mcsh_logger* logger, mcsh_status* status)
{
  char t[64];
  loop_result result = {0};
  switch (status->code)
  {
    case MCSH_PROTO:
      valgrind_fail_msg("found MCSH_PROTO");
      break;
    case MCSH_BREAK:
      LOG(MCSH_LOG_CONTROL, MCSH_INFO, "loop_check: caught break");
      status->code = MCSH_OK;
      result.loop_break = true;
      break;
    case MCSH_CONTINUE:
      LOG(MCSH_LOG_CONTROL, MCSH_INFO, "loop_check: caught continue");
      status->code = MCSH_OK;
      break;
    case MCSH_EXCEPTION:
      LOG(MCSH_LOG_CONTROL, MCSH_INFO,
          "loop_check: hit exception: '%s' '%s'",
          status->exception->tag, status->exception->text);
      result.loop_return = true;
      break;
    case MCSH_EXIT:
    case MCSH_RETURN:
      mcsh_code_name(status->code, t);
      LOG(MCSH_LOG_CONTROL, MCSH_INFO, "loop: caught code: %s", t);
      result.loop_return = true;
      break;
    case MCSH_OK:
      ;  // OK
  }
  return result;
}

static bool set_params(list_array* A, mcsh_value* f,
                       mcsh_entry* entry, list_array** frame_args,
                       mcsh_status* status);

static bool
mcsh_value_call(mcsh_module* module, mcsh_value* f,
                list_array* A, mcsh_value** output,
                mcsh_status* status)
{
  if (f->type != MCSH_VALUE_FUNCTION)
    RAISE(status, NULL, 0, "mcsh.invalid_type",
          "attempt to call a variable that is not a function");
  mcsh_function* function = f->function;
  mcsh_block* block = function->block;
  // Default to success:
  status->code = MCSH_OK;
  mcsh_entry* entry = malloc(sizeof(*entry));
  switch (function->type)
  {
    case MCSH_FN_NORMAL:
      mcsh_entry_init_frame(entry, module->vm->stack.current);
      mcsh_log(&module->vm->logger, MCSH_LOG_EVAL, MCSH_DEBUG,
               "call(): frame init: %zi:%zi",
               entry->depth, entry->id);
      break;
    case MCSH_FN_INPLACE:
      mcsh_entry_init_scope(entry, module->vm->stack.current);
      printf("call(): scope: %"PRId64":%"PRIu64"\n",
             entry->depth, entry->id);
      break;
    case MCSH_FN_MACRO:
      mcsh_entry_init_macro(entry, module->vm->stack.current);
      printf("call(): macro: %"PRId64":%"PRIu64"\n",
             entry->depth, entry->id);
      break;
  }
  module->vm->stack.current = entry;
  list_array* frame_args = NULL;
  bool rc;
  rc = set_params(A, f, entry, &frame_args, status);
  CHECK(rc, "call(): set_params() failed!");
  if (status->code != MCSH_OK)
  {
    // Binding failed: leave the callee's frame before propagating.
    module->vm->stack.current = entry->parent;
    return true;
  }
  // A normal function owns its argument list for $0, $1, $@ and $*;
  // an inplace or macro call shares its caller's (see mcsh_args()).
  if (frame_args != NULL)
  {
    entry->args  = frame_args;
    entry->shift = 0;
  }
  // The body runs from its first statement.  module->instruction is
  // only for resuming the module's own statements, so save it.
  int saved_instruction = module->instruction;
  module->instruction = 0;
  rc = mcsh_stmts_execute(module, &block->stmts, output, status);
  module->instruction = saved_instruction;
  CHECK(rc, "call(): failed for '%s'", function->name);
  mcsh_log(&module->vm->logger, MCSH_LOG_EVAL, MCSH_DEBUG,
           "call(): frame drop: %zi:%zi", entry->depth, entry->id);
  if (status->code == MCSH_RETURN)
    status->code = MCSH_OK;
  module->vm->stack.current = entry->parent;
  if (frame_args != NULL)
  {
    // Frees the list only: the values belong to the caller.
    entry->args = NULL;
    list_array_free(frame_args);
  }
  return true;
}

bool
mcsh_user_prompt(mcsh_module* module, char** prompt, mcsh_status* status)
{
  *prompt = NULL;
  mcsh_logger* logger = &module->vm->logger;
  mcsh_value* f;
  if (! mcsh_stack_search(logger, module->vm->stack.current,
                          "prompt", &f))
    return true;
  if (f->type != MCSH_VALUE_FUNCTION)
    return true;

  list_array A;
  list_array_init(&A, 1);
  list_array_add(&A, mcsh_value_new_string("prompt"));
  mcsh_value* result = NULL;
  status->code = MCSH_OK;
  mcsh_value_call(module, f, &A, &result, status);
  list_array_finalize(&A);

  if (status->code != MCSH_OK || result == NULL)
  {
    // A failing prompt function must not stop the session:
    // report it and fall back to the default prompt.
    fprintf(stderr, "mcsh: prompt function failed; "
            "using the default prompt\n");
    status->code = MCSH_OK;
    return true;
  }

  // The result is an unowned temporary (refs == 0): copy, don't drop
  buffer B;
  buffer_init(&B, 64);
  mcsh_value_buffer(logger, result, &B);
  *prompt = strdup(B.data);
  buffer_finalize(&B);
  return true;
}

static inline bool set_positional_next(mcsh_signature* sg,
                                       mcsh_value* value, bool text,
                                       mcsh_parameters* P,
                                       mcsh_status* status);

static inline bool set_positional_at(mcsh_signature* sg,
                                     mcsh_value* value, bool text,
                                     mcsh_parameters* P, uint16_t j,
                                     mcsh_status* status);

static inline bool set_named(mcsh_signature* sg, mcsh_arg* arg,
                             mcsh_parameters* P, mcsh_status* status);

static inline bool set_defaults(mcsh_signature* sg,
                                mcsh_parameters* P,
                                mcsh_status* status);

static inline void parameters_init(mcsh_parameters* P,
                                   mcsh_signature* sg);

static inline bool
arg_name_is_positional(mcsh_value* name)
/** True if the arg name is a non-negative integer index (e.g. script
    args named "0", "1", ...), which we treat as positional. */
{
  if (name->type != MCSH_VALUE_STRING) return false;
  const char* s = name->string;
  if (s[0] == '\0') return false;
  for (const char* p = s; *p != '\0'; p++)
    if (*p < '0' || *p > '9') return false;
  return true;
}

/** If `value` is a flag token "-name" naming a flag slot, return that
    slot's index; otherwise -1.  Shared by command-line and function-call
    parameterization. */
static int
flag_slot_for(mcsh_signature* sg, mcsh_value* value)
{
  if (value == NULL || value->type != MCSH_VALUE_STRING) return -1;
  const char* s = value->string;
  if (s[0] != '-' || s[1] == '\0') return -1;
  const char* name = s + 1;
  for (uint16_t j = 0; j < sg->count; j++)
    if (sg->slots[j].flag && strcmp(sg->slots[j].name, name) == 0)
      return j;
  return -1;
}

bool
mcsh_parameterize(mcsh_signature* sg, list_array* A,
                  mcsh_parameters* P, mcsh_status* status)
/**
   A: list of mcsh_arg*
   RAISEs exceptions
 */
{
  mcsh_logger* logger = &mcsh.logger;
  LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "parameterize A=%zi", A->size);
  parameters_init(P, sg);

  for (size_t i = 0; i < A->size; i++)
  {
    mcsh_arg* arg = list_array_get(A, i);
    if (arg->name == NULL)
    {
      LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "parameterize got: NULL");
    }
    else
    {
      LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "parameterize got: '%s'",
          arg->name->string);
    }

    // A numeric name (e.g. script args named "0", "1", ...) is treated
    // as positional; only a non-numeric name selects a slot by name.
    bool positional = arg->name == NULL || arg_name_is_positional(arg->name);

    // Flag token "-name": set the matching flag slot.  A bool flag is
    // presence-only; any other flag consumes the next token as its value.
    int fj = positional ? flag_slot_for(sg, arg->value) : -1;
    if (fj >= 0)
    {
      if (sg->slots[fj].type == MCSH_VALUE_BOOL)
      {
        set_positional_at(sg, mcsh_value_new_bool(true), false,
                          P, fj, status);
      }
      else
      {
        i++;
        RAISE_IF(i >= A->size, status, NULL, 0, "mcsh.invalid_arguments",
                 "flag '-%s' requires a value", sg->slots[fj].name);
        mcsh_arg* next = list_array_get(A, i);
        set_positional_at(sg, next->value, next->text, P, fj, status);
      }
      PROPAGATE(status);
      continue;
    }

    if (positional)
      set_positional_next(sg, arg->value, arg->text, P, status);
    else
      set_named(sg, arg, P, status);
    // Propagate the specific exception (e.g. invalid type) raised above:
    PROPAGATE(status);
  }

  set_defaults(sg, P, status);
  LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "parameterize OK");
  return true;
}

static inline void
parameters_init(mcsh_parameters* P, mcsh_signature* sg)
/** Initialize P using sg as a reference for sizes */
{
  P->count = 0;
  P->names  = calloc_checked(sg->count, sizeof(char*));
  P->values = calloc_checked(sg->count, sizeof(mcsh_value*));
  // Nothing is allocated if list_size == 0:
  int list_size = sg->extras ? 4 : 0;
  list_array_init(&P->extra_names,  list_size);
  list_array_init(&P->extra_values, list_size);
  list_array_init(&P->positional,   4);
}

void
mcsh_parameters_finalize(mcsh_parameters* P)
{
  for (int i = 0; i < P->count; i++)
  {
    free(P->names[i]);
    mcsh_value_drop(NULL, P->values[i]);
  }
  free(P->names);
  free(P->values);
  list_array_finalize(&P->extra_names);
  list_array_finalize(&P->extra_values);
  list_array_finalize(&P->positional);
}

mcsh_value*
mcsh_rest_list(mcsh_vm* vm, mcsh_parameters* P)
{
  size_t n = P->extra_values.size;
  mcsh_value* result = mcsh_value_new_list_sized(vm, n);
  for (size_t k = 0; k < n; k++)
  {
    mcsh_value* v = list_array_get(&P->extra_values, k);
    mcsh_value_grab(NULL, v);
    list_array_add(result->list, v);
  }
  return result;
}

/** Convert value to type where MCSH allows it; otherwise return value
    itself, and the caller's type check reports the mismatch.
      int:   from text that is an integer
      float: from an int, or from text that is a number
      bool:  from the int 0 or 1, or from text true, false, 0 or 1
    text is true for a string from the command line; a quoted string
    in a function call stays a string. */
static mcsh_value*
coerce(mcsh_value* value, mcsh_value_type type, bool text)
{
  // A variable passed as an argument arrives as a link: check its value
  mcsh_resolve(value);
  if (value->type == type) return value;
  bool from_text = text && value->type == MCSH_VALUE_STRING;
  int64_t i;
  double  d;
  bool    b;
  switch (type)
  {
    case MCSH_VALUE_INT:
      if (from_text && is_integer(value->string, &i))
        return mcsh_value_new_int(i);
      break;
    case MCSH_VALUE_FLOAT:
      if (value->type == MCSH_VALUE_INT)
        return mcsh_value_new_float((double) value->integer);
      if (from_text && is_integer(value->string, &i))
        return mcsh_value_new_float((double) i);
      if (from_text && is_float(value->string, &d))
        return mcsh_value_new_float(d);
      break;
    case MCSH_VALUE_BOOL:
      if (value->type == MCSH_VALUE_INT &&
          (value->integer == 0 || value->integer == 1))
        return mcsh_value_new_bool(value->integer == 1);
      if (from_text && is_boolean(value->string, &b))
        return mcsh_value_new_bool(b);
      if (from_text && is_integer(value->string, &i) &&
          (i == 0 || i == 1))
        return mcsh_value_new_bool(i == 1);
      break;
    default:
      break;
  }
  return value;
}

/** Bind a positional argument: to the next free non-flag slot, or
    else to the rest parameter.  Records it in P->positional. */
static inline bool
set_positional_next(mcsh_signature* sg, mcsh_value* value, bool text,
                    mcsh_parameters* P, mcsh_status* status)
{
  for (uint16_t j = 0; j < sg->count; j++)
  {
    // Flag slots are filled by "-name", never positionally.
    if (sg->slots[j].flag) continue;
    if (P->values[j] == NULL)
    {
      set_positional_at(sg, value, text, P, j, status);
      PROPAGATE(status);
      // Record the bound (possibly converted) value:
      list_array_add(&P->positional, P->values[j]);
      return true;
    }
  }

  if (! sg->extras)
  {
    buffer B;
    buffer_init(&B, 64);
    mcsh_value_buffer(NULL, value, &B);
    mcsh_raise(status, NULL, 0, "mcsh.invalid_arguments",
               "too many arguments: unexpected '%s'", B.data);
    buffer_finalize(&B);
    return true;
  }
  printf("set extra:\n");
  mcsh_value* bound = value;
  if (sg->rest_type != MCSH_VALUE_ANY)
  {
    bound = coerce(value, sg->rest_type, text);
    const char* rname = sg->rest != NULL ? sg->rest : "...";
    TYPE_CHECK(bound, sg->rest_type, status, rname,
               P->extra_values.size, "bad type");
  }
  list_array_add(&P->extra_names,  NULL);
  list_array_add(&P->extra_values, bound);
  list_array_add(&P->positional,   bound);
  return true;
}

static inline bool
set_positional_at(mcsh_signature* sg, mcsh_value* value, bool text,
                  mcsh_parameters* P, uint16_t j,
                  mcsh_status* status)
{
  mcsh_logger* logger = &mcsh.logger;
  LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "set_positional_at: %i", j);
  char* name = sg->slots[j].name;
  if (sg->slots[j].type != MCSH_VALUE_ANY)
  {
    value = coerce(value, sg->slots[j].type, text);
    TYPE_CHECK(value, sg->slots[j].type, status, name, j,
               "bad type");
  }

  P->names[j] = strdup_null_checked(sg->slots[j].name);
  P->count++;
  P->values[j] = value;
  mcsh_value_grab(NULL, value);
  return true;
}

static inline bool
set_named(mcsh_signature* sg, mcsh_arg* arg,
          mcsh_parameters* P, mcsh_status* status)
{
  buffer name;
  buffer_init(&name, 64);
  mcsh_value_buffer(NULL, arg->name, &name);
  bool found = false;
  for (uint16_t j = 0; j < sg->count; j++)
  {
    if (strcmp(sg->slots[j].name, name.data) == 0)
    {
      if (P->values[j] != NULL)
      {
        mcsh_raise(status, NULL, 0, "mcsh.invalid_arguments",
                   "argument given more than once: '%s'",
                   name.data);
        buffer_finalize(&name);
        return true;
      }
      // Assign by slot index; this type-checks the value:
      set_positional_at(sg, arg->value, arg->text, P, j, status);
      found = true;
      break;
    }
  }

  if (!found)
    mcsh_raise(status, NULL, 0, "mcsh.invalid_arguments",
               "no such argument: '%s'", name.data);

  buffer_finalize(&name);
  return true;
}

static inline bool
set_defaults(mcsh_signature* sg, mcsh_parameters* P,
             mcsh_status* status)
{
  mcsh_logger* logger = &mcsh.logger;
  for (uint16_t j = 0; j < sg->count; j++)
  {
    LOG(MCSH_LOG_CONTROL, MCSH_DEBUG, "set_defaults: j=%i", j);
    if (P->values[j] == NULL)
    {
      if (sg->slots[j].dflt != NULL)
      {
        set_positional_at(sg, sg->slots[j].dflt, false, P, j, status);
        PROPAGATE(status);
      }
      else
      {
        // printf("did not assign to: '%s'\n", sg->slots[j].name);
        RAISE(status, NULL, 0,
              "mcsh.invalid_arguments",
              "did not assign to: '%s'", sg->slots[j].name);
      }
    }
  }
  return true;
}

static inline size_t
ptrs_length(void** P)
{
  size_t result = 0;
  while (true)
  {
    if (P[result] == NULL) break;
    result++;
  }
  return result;
}

void
mcsh_strings_to_args(mcsh_vm* vm, char** A, list_array* L)
{
  size_t N = ptrs_length((void**) A);
  list_array_init(L, N);
  for (size_t i = 0; i < N; i++)
  {
    mcsh_arg* arg = malloc_checked(sizeof(*arg));
    // NOTE: The numeric name ("0", "1", ...) is treated as positional by
    // mcsh_parameterize() (see arg_name_is_positional()).
    char* t = A[i];
    mcsh_arg_init(arg, mcsh_value_new_stringv("%zi", i),
                  mcsh_value_new(t));
    // Command-line text: converted to the parameter's type on binding
    arg->text = true;
    list_array_add(L, arg);
  }
}

bool
mcsh_parameters_print(mcsh_parameters* P)
{
  buffer B;
  buffer_init(&B, 128);
  printf("parameters: [%p] %i+%zi\n",
         P, P->count, P->extra_names.size);
  for (uint16_t i = 0; i < P->count; i++)
  {
    mcsh_value_buffer(NULL, P->values[i], &B);
    printf(" %i '%s'='%s'\n", i, P->names[i], B.data);
    buffer_reset(&B);
  }
  if (P->extra_names.size > 0) printf("extras:\n");
  for (uint16_t i = 0; i < P->extra_names.size; i++)
  {
    char*       name  = list_array_get(&P->extra_names,  i);
    mcsh_value* value = list_array_get(&P->extra_values, i);
    mcsh_value_buffer(NULL, value, &B);
    printf(" %i '%s'='%s'\n", i, name, B.data);
    buffer_reset(&B);
  }

  buffer_finalize(&B);

  return true;
}

static bool
set_params(list_array* A, mcsh_value* f, mcsh_entry* entry,
           list_array** frame_args, mcsh_status* status)
/** Set up mcsh_entry with function call parameterization
    A: list of mcsh_value* : including function name!
    f: mcsh_value<function>
    entry: the current stack frame
    frame_args: OUT: for a normal function, a new list for $0, $1, ...
                (the caller frees it); untouched otherwise
 */
{
  // mcsh_value* function_name_value = A->data[0];
  // char* function_name = function_name_value->string;

  mcsh_logger* logger = &entry->stack->vm->logger;

  LOG(MCSH_LOG_DATA, MCSH_INFO,
      "set_params: slots=%zi arguments=%zi",
      f->function->signature.count, A->size-1);

  mcsh_parameters P;

  // List of mcsh_arg:
  list_array L;
  list_array_init(&L, A->size - 1);
  // List A includes the function name at index 0: skip it.
  for (size_t j = 1; j < A->size; j++)
  {
    mcsh_value* v = list_array_get(A, j);
    mcsh_arg* arg = malloc_checked(sizeof(*arg));
    // A "=" marker token (emitted by pair_to_stmt() for a name=value
    // tag) introduces a named argument: the next two values are the
    // parameter name and its value.
    if (v->type == MCSH_VALUE_STRING && strcmp(v->string, "=") == 0
        && j + 2 < A->size)
    {
      arg->name  = list_array_get(A, j + 1);
      arg->value = list_array_get(A, j + 2);
      j += 2;
    }
    else
    {
      arg->name  = NULL;
      arg->value = v;
    }
    list_array_add(&L, arg);
  }

  mcsh_signature* sg = &f->function->signature;
  bool rc = mcsh_parameterize(sg, &L, &P, status);
  valgrind_assert(rc);
  // On a binding error, some slots may be unbound: bind nothing.
  PROPAGATE(status);
  if (LOG_CHECK(MCSH_LOG_DATA, MCSH_DEBUG)) mcsh_parameters_print(&P);

  for (int i = 0; i < P.count; i++)
  {
    // show("set parameter to stack entry: %i", i);
    char*       name  = P.names[i];
    LOG(MCSH_LOG_DATA, MCSH_TRACE, "param: '%s'", name);
    mcsh_value* value = P.values[i];
    strmap_add(&entry->vars, name, value);
    mcsh_value_grab(logger, value);
  }

  // A named rest parameter is a list of the leftover arguments
  if (sg->rest != NULL)
  {
    mcsh_value* rest = mcsh_rest_list(entry->stack->vm, &P);
    strmap_add(&entry->vars, sg->rest, rest);
    mcsh_value_grab(logger, rest);
  }

  // A normal function's $0, $1, $@ and $*: its name, then its
  // positional arguments (not flags or name=value arguments)
  if (f->function->type == MCSH_FN_NORMAL)
  {
    list_array* FA = list_array_construct(P.positional.size + 1);
    list_array_add(FA, A->data[0]);
    for (size_t k = 0; k < P.positional.size; k++)
      list_array_add(FA, P.positional.data[k]);
    *frame_args = FA;
  }
  return true;
}

static void print_spaces(int count);

void
mcsh_module_print(mcsh_module* module, int indent)
{
  print_spaces(indent);
  printf("<< module: [%i] \"%s\"\n",
         module->instruction, module->name);
  for (size_t i = 0; i < module->stmts.stmts.size; i++)
  {
    mcsh_stmt* stmt = module->stmts.stmts.data[i];
    mcsh_stmt_print(stmt, indent);
  }
  print_spaces(indent);
  printf(">>\n");
}

void
mcsh_stmt_print(mcsh_stmt* stmt, int indent)
{
  print_spaces(indent);
  printf("S:");
  for (size_t i = 0; i < stmt->things.size; i++)
  {
    mcsh_thing* thing = stmt->things.data[i];
    mcsh_thing_show(thing, indent);
    if (i < stmt->things.size - 1)
      printf(" ");
  }
  printf("\n");
}

void
mcsh_thing_show(mcsh_thing* thing, int indent)
{
  switch (thing->type)
  {
    case MCSH_THING_NULL:
      printf("SHOW:NULL!!!\n");
      break;
    case MCSH_THING_TOKEN:
      mcsh_token_print(thing->data.token);
      break;
    case MCSH_THING_STMT:
      mcsh_stmt_print(thing->data.stmt, indent);
      break;
    case MCSH_THING_BLOCK:
      mcsh_block_print(thing->data.block, indent);
      break;
    case MCSH_THING_SUBCMD:
      mcsh_subcmd_print(thing->data.subcmd, indent);
      break;
    case MCSH_THING_SUBFUN:
      mcsh_subfun_print(thing->data.subfun, indent);
      break;
    default:
      valgrind_fail();
  }
}

void
mcsh_block_print(mcsh_block* block, int indent)
{
  printf("{\n");
  for (size_t i = 0; i < block->stmts.stmts.size; i++)
  {
    mcsh_stmt* stmt = block->stmts.stmts.data[i];
    mcsh_stmt_print(stmt, indent+2);
  }
  print_spaces(indent);
  printf("}");
}

void
mcsh_subcmd_print(mcsh_subcmd* subcmd, int indent)
{
  printf("$((\n");
  for (size_t i = 0; i < subcmd->stmts.stmts.size; i++)
  {
    mcsh_stmt* stmt = subcmd->stmts.stmts.data[i];
    mcsh_stmt_print(stmt, indent+2);
  }
  print_spaces(indent);
  printf("))");
}

void
mcsh_subfun_print(mcsh_subfun* subfun, int indent)
{
  printf("((\n");
  for (size_t i = 0; i < subfun->stmts.stmts.size; i++)
  {
    mcsh_stmt* stmt = subfun->stmts.stmts.data[i];
    mcsh_stmt_print(stmt, indent+2);
  }
  print_spaces(indent);
  printf("))");
}

void
mcsh_token_print(mcsh_token* token)
{
  printf("TOKEN:'%s'", token->text);
}

static void
node_show_op(mcsh_node* node, int indent)
{
  mcsh_operator* op = node->children.data[0];
  char t[4];
  op_to_string(t, *op);
  // printf("OP: %i\n", *op);
  printf("OP: %s %p %i\n", t, node, node->type);
  int count = (*op == MCSH_OP_TERN) ? 3 : 2;
  for (int i = 1; i <= count; i++)
    mcsh_node_print(node->children.data[i], indent+2);
}

void
mcsh_node_print(mcsh_node* node, int indent)
{
  print_spaces(indent);
  print_spaces(indent);
  if (node == NULL)
  {
    printf("NULL\n");
    return;
  }

  switch (node->type)
  {
    case MCSH_NODE_TYPE_TOKEN:
      printf("TOKEN: '%s' line=%i\n",
             (char*) node->children.data[0], node->line);
      break;
    case MCSH_NODE_TYPE_OP:
      node_show_op(node, indent);
      break;
    case MCSH_NODE_TYPE_PAIR:
      printf("PAIR\n");
      mcsh_node_print(node->children.data[0], indent+2);
      mcsh_node_print(node->children.data[1], indent+2);
      break;
    case MCSH_NODE_TYPE_STMTS:
      printf("STMTS\n");
      mcsh_node_print(node->children.data[0], indent+2);
      mcsh_node_print(node->children.data[1], indent+2);
      break;
    case MCSH_NODE_TYPE_BLOCK:
      printf("BLOCK\n");
      mcsh_node_print(node->children.data[0], indent+2);
      break;
    case MCSH_NODE_TYPE_SUBCMD:
      printf("SUBCMD\n");
      mcsh_node_print(node->children.data[0], indent+2);
      break;
    case MCSH_NODE_TYPE_SUBFUN:
      printf("SUBFUN\n");
      mcsh_node_print(node->children.data[0], indent+2);
      break;
    case MCSH_NODE_TYPE_TAG:
      printf("TAG\n");
      mcsh_node_print(node->children.data[0], indent+2);
      mcsh_node_print(node->children.data[1], indent+2);
      break;
    default:
      valgrind_fail_msg("mcsh_node_print(): "
                        "node type unknown: %i", node->type);
  }
}

static void
print_spaces(int count)
{
  for (int i = 0; i < count; i++)
    printf(" ");
}

static void
mcsh_node_to_module(mcsh_module* module, mcsh_thing* parent,
                    mcsh_node* node)
{
  valgrind_assert(node != NULL);
  bool added = false;
  node_to_stmts(module, parent, node, &module->stmts, &added);
}

static void pair_to_stmt(mcsh_module* module,
                         mcsh_thing* parent,
                         mcsh_node* node, mcsh_stmt* stmt);

static void
node_to_stmts(mcsh_module* module, mcsh_thing* parent,
              mcsh_node* node,
              mcsh_stmts* stmts,
              // Top-level call should initialize this to false:
              // if it wants a result (may be NULL)
              bool* added)
{
  // printf("node_to_stmts\n");
  valgrind_assert(node->type = MCSH_NODE_TYPE_STMTS);
  mcsh_node* left = node->children.data[0];
  if (left != NULL)
    node_to_stmts(module, parent, left, stmts, added);
  mcsh_node* right = node->children.data[1];
  if (right != NULL)
  {
    mcsh_stmt* stmt = mcsh_stmt_new(module, NULL, right->line);
    list_array_add(&stmts->stmts, stmt);
    pair_to_stmt(module, parent, right, stmt);
    if (added != NULL && !*added)
    {
      module->instruction = stmts->stmts.size - 1;
      *added = true;
    }
  }
}

static mcsh_thing* node_to_thing(mcsh_module* module,
                                 mcsh_thing* parent,
                                 mcsh_node* node);

static void
pair_to_stmt(mcsh_module* module, mcsh_thing* parent,
             mcsh_node* node, mcsh_stmt* stmt)
{
  // printf("node_to_stmt\n");
  valgrind_assert(node->type = MCSH_NODE_TYPE_PAIR);
  mcsh_node* left = node->children.data[0];
  if (left != NULL)
    pair_to_stmt(module, parent, left, stmt);
  mcsh_node* right = node->children.data[1];
  valgrind_assert(right != NULL);
  if (right->type == MCSH_NODE_TYPE_TAG)
  {
    mcsh_node* name_node  = right->children.data[0];
    mcsh_node* value_node = right->children.data[1];
    list_array_add(&stmt->things,
                   mcsh_thing_token_new_string(module, "="));
    list_array_add(&stmt->things,
                   node_to_thing(module, parent, name_node));
    list_array_add(&stmt->things,
                   node_to_thing(module, parent, value_node));
  }
  else
  {
    mcsh_thing* thing = node_to_thing(module, parent, right);
    list_array_add(&stmt->things, thing);
  }
}

mcsh_thing*
mcsh_thing_token_new_value(mcsh_module* module, mcsh_value* value)
{
  mcsh_thing* result;
  switch (value->type)
  {
    case MCSH_VALUE_STRING:
      result = mcsh_thing_token_new_string(module, value->string);
      break;
    case MCSH_VALUE_INT:
      result = mcsh_thing_token_new_int(module, value->integer);
      break;
    default:
    {
      // Other values (bool, float) are passed as their text, e.g. bg true
      buffer B;
      buffer_init(&B, 32);
      mcsh_value_buffer(NULL, value, &B);
      result = mcsh_thing_token_new_string(module, B.data);
      buffer_finalize(&B);
      break;
    }
  }
  return result;
}

static mcsh_thing* node_to_thing_token(mcsh_module* module,
                                       mcsh_node* node);
static mcsh_thing* node_to_thing_block(mcsh_module* module,
                                       mcsh_thing* parent,
                                       mcsh_node* node);
static mcsh_thing* node_to_thing_subcmd(mcsh_module* module,
                                       mcsh_thing* parent,
                                       mcsh_node* node);
static mcsh_thing* node_to_thing_subfun(mcsh_module* module,
                                       mcsh_thing* parent,
                                       mcsh_node* node);

static mcsh_thing*
node_to_thing(mcsh_module* module, mcsh_thing* parent,
              mcsh_node* node)
{
  mcsh_thing* thing = NULL;
  switch (node->type)
  {
    case MCSH_NODE_TYPE_TOKEN:
      thing = node_to_thing_token(module, node);
      break;
    case MCSH_NODE_TYPE_BLOCK:
      thing = node_to_thing_block(module, parent, node);
      break;
    case MCSH_NODE_TYPE_SUBCMD:
      thing = node_to_thing_subcmd(module, parent, node);
      break;
    case MCSH_NODE_TYPE_SUBFUN:
      thing = node_to_thing_subfun(module, parent, node);
      break;
    default:
      valgrind_fail();
  }
  return thing;
}

/** The documentation of each word of a statement, indexed like the
    values of the statement.  Returns NULL when the words and values do
    not line up one to one (e.g. after word splitting), or when no word
    has documentation.  The caller frees the array (not its strings). */
static char**
token_docs(mcsh_stmt* stmt, size_t nvalues)
{
  size_t n = list_array_size(&stmt->things);
  if (n != nvalues)
    return NULL;
  bool any = false;
  for (size_t i = 0; i < n; i++)
  {
    mcsh_thing* thing = stmt->things.data[i];
    if (thing->type == MCSH_THING_TOKEN && thing->data.token->doc != NULL)
      any = true;
  }
  if (!any)
    return NULL;
  char** docs = malloc_checked(n * sizeof(char*));
  for (size_t i = 0; i < n; i++)
  {
    mcsh_thing* thing = stmt->things.data[i];
    docs[i] = thing->type == MCSH_THING_TOKEN ? thing->data.token->doc : NULL;
  }
  return docs;
}

static mcsh_thing*
node_to_thing_token(mcsh_module* module, mcsh_node* node)
{
  char* token = node->children.data[0];
  // printf("node_to_thing_token: '%s'\n", token);
  mcsh_thing* thing = mcsh_thing_token_new_string(module, token);
  thing->data.token->quoted = node->quoted;
  // "text"@{doc} carries its doc as the second child (see
  // mcsh_script_token)
  if (node->children.size > 1)
    thing->data.token->doc = strdup_checked(node->children.data[1]);
  // An unquoted x@{doc} keeps x as the text and doc as the documentation
  if (! node->quoted)
  {
    const char* at = strstr(token, "@{");
    size_t n = strlen(token);
    if (at != NULL && n >= at - token + 3 && token[n - 1] == '}')
    {
      size_t text_len = at - token;
      size_t doc_len  = n - text_len - 3;
      char* text = malloc_checked(text_len + 1);
      memcpy(text, token, text_len);
      text[text_len] = '\0';
      free(thing->data.token->text);
      thing->data.token->text = text;
      // Leading and trailing white space around the doc is not part of it
      const char* d = at + 2;
      const char* end = d + doc_len;
      while (d < end && isspace((unsigned char) *d)) d++;
      while (end > d && isspace((unsigned char) end[-1])) end--;
      thing->data.token->doc = strndup(d, end - d);
    }
  }
  return thing;
}

static mcsh_thing*
node_to_thing_block(mcsh_module* module, mcsh_thing* parent,
                    mcsh_node* node)
{
  mcsh_node* child = node->children.data[0];
  // printf("node_to_thing_block.\n");
  // mcsh_thing* thing = mcsh_thing_construct_token(token);
  mcsh_thing* block = mcsh_thing_block_new(module, parent, -1);
  node_to_stmts(module, parent,
                child, &block->data.block->stmts, NULL);
  return block;
}

static mcsh_thing*
node_to_thing_subcmd(mcsh_module* module, mcsh_thing* parent,
                    mcsh_node* node)
{
  mcsh_node* child = node->children.data[0];
  mcsh_thing* subcmd = mcsh_thing_subcmd_new(module, parent, -1);
  node_to_stmts(module, parent,
                child, &subcmd->data.subcmd->stmts, NULL);
  return subcmd;
}

static mcsh_thing*
node_to_thing_subfun(mcsh_module* module, mcsh_thing* parent,
                    mcsh_node* node)
{
  mcsh_node* child = node->children.data[0];
  // printf("node_to_thing_subfun.\n");
  // mcsh_thing* thing = mcsh_thing_construct_token(token);
  mcsh_thing* subfun = mcsh_thing_subfun_new(module, parent, -1);
  node_to_stmts(module, parent,
                child, &subfun->data.subfun->stmts, NULL);
  return subfun;
}

static void
vm_global_free(UNUSED void* context,
               UNUSED const char* k, UNUSED void* v)
{
  // printf("vm_global_free: '%s'\n", k);
}

void
mcsh_entry_free(mcsh_entry* entry)
{
  mcsh_logger* logger = &entry->stack->vm->logger;
  LOG(MCSH_LOG_DATA, MCSH_DEBUG,
      "entry_free: %p %zi", entry, entry->vars.size);
  strmap* map = &entry->vars;
  for (size_t i = 0; i < map->size; i++)
    if (map->data[i] != NULL)
      mcsh_value_drop(logger, map->data[i]);
  strmap_finalize(map);
  free(entry);
}

static void
stack_finalize(mcsh_stack* stack)
{
  mcsh_entry_free(stack->current);
}

void
mcsh_vm_stop(mcsh_vm* vm)
{
  mcsh_log(&vm->logger, MCSH_LOG_CORE, MCSH_DEBUG,
           "VM stop ...");
  mcsh_module_finalize(vm->main);

  mcsh.vms[vm->id] = NULL;
  mcsh.vm_count--;
  stack_finalize(&vm->stack);
  // mcsh_entry_free(vm->entry_main);
  mcsh_log(&vm->logger, MCSH_LOG_DATA, MCSH_DEBUG,
           "free globals");
  table_free_callback(&vm->globals, false, vm_global_free, NULL);
  mcsh_data_finalize(vm);
  free(vm->main);
}

static void system_finalize(mcsh_system* mcsh);

void
mcsh_finalize()
{
  char text[64];
  thing_str(mcsh.parse_state.target, text);
  // printf("mcsh_finalize: parse_target is %s\n", text);
  free(mcsh.parse_state.target);
  mcsh_builtins_finalize();
  if (terms_in.size > 0)
    printf("warning: terms_in has size %zi\n", terms_in.size);
  list_array_finalize(&terms_in);
  mcsh_script_lex_destroy();
  system_finalize(&mcsh);
}

static void
system_finalize(mcsh_system* sys)
{
  null(&sys->vms);
}

static void expr_scan_exception(mcsh_status* status);

bool
mcsh_expr_scan(char* code, mcsh_node** node,
               mcsh_status* status)
{
  mcsh_expr_source_set(code);

  mcsh_expr_grammar_status = true;

  // Call to Bison parser:
  mcsh_expr_parse();

  if (! mcsh_expr_grammar_status)
  {
    *node = NULL;
    expr_scan_exception(status);
    return true;  // status is EXCEPTION
  }

  // mcsh_node_print(mcsh.parse_state.output, 0);

  *node = mcsh.parse_state.output;
  return true;
}

static void
expr_scan_exception(mcsh_status* status)
{
  char* source = NULL;
  int line = mcsh_expr_line;
  mcsh_raise(status, source, line,
             "mcsh.syntax_error",
             mcsh_expr_grammar_message);
  null(&mcsh_expr_grammar_message);
}

static bool mcsh_expr_eval_op(mcsh_vm* vm, mcsh_expr* expr,
                              mcsh_value** output, mcsh_status* status);

static bool mcsh_expr_eval_call(mcsh_vm* vm, mcsh_expr* expr,
                                mcsh_value** output, mcsh_status* status);

bool
mcsh_expr_eval(mcsh_vm* vm, mcsh_expr* expr, mcsh_value** output,
              mcsh_status* status)
{
  // printf("mcsh_expr_eval(%p)\n", expr);
  if (expr == NULL)
  {
    maybe_assign(output, &mcsh_null);
    return true;
  }
  mcsh_value* value = NULL;
  switch (expr->type)
  {
    case MCSH_EXPR_TYPE_TOKEN:
      // printf("eval: token\n");
      if (output != NULL)
      {
        char* text = expr->children.data[0];
        if (expr->quoted)
        {
          // A quoted literal is always a string, regardless of content.
          value = mcsh_value_new_string(text);
        }
        else
        {
          int64_t i;
          double  f;
          bool    b;
          if (is_boolean(text, &b))
            value = mcsh_value_new_bool(b);
          else if (is_integer(text, &i))
            value = mcsh_value_new_int(i);
          else if (is_float(text, &f))
            value = mcsh_value_new_float(f);
          else
            value = mcsh_value_new_string(text);
        }
      }
      break;
    case MCSH_EXPR_TYPE_STMTS:
      // printf("eval: stmts\n");
      if (expr->children.size == 0)
        value = &mcsh_null;
      else
      {
        size_t stmt_index = 0;
        if (expr->children.size > 1)
          for (; stmt_index < expr->children.size-1; stmt_index++)
          {
            // printf("eval: stmts %zi\n", stmt_index);
            fflush(stdout);
            mcsh_expr_eval(vm, expr->children.data[stmt_index], NULL,
                          status);
            PROPAGATE(status);
          }
        // printf("eval: stmt root\n");
        fflush(stdout);
        mcsh_expr_eval(vm, expr->children.data[stmt_index], &value,
                      status);
        PROPAGATE(status);
      }
      break;
    case MCSH_EXPR_TYPE_OP:
      mcsh_expr_eval_op(vm, expr, &value, status);
      PROPAGATE(status);
      break;
    case MCSH_EXPR_TYPE_CALL:
      mcsh_expr_eval_call(vm, expr, &value, status);
      PROPAGATE(status);
      break;
  }
  if (output != NULL)
  {
    *output = value;
    char t[64];
    mcsh_to_string(&vm->logger, t, 64, value);
    // printf("eval: %i %s\n", value->type, t);
  }
  /* else */
  /*   printf("eval: NULL\n"); */
  return true;
}

static inline bool eval_binary(mcsh_vm* vm, mcsh_operator op,
                               list_array* operands,
                               mcsh_value** output, mcsh_status* status);

static inline bool
is_math_op(mcsh_operator op)
{
  return
    op == MCSH_OP_PLUS  ||
    op == MCSH_OP_MINUS ||
    op == MCSH_OP_MULT  ||
    op == MCSH_OP_DIV   ||
    op == MCSH_OP_IDIV  ||
    op == MCSH_OP_MOD   ||
    op == MCSH_OP_EQ    ||
    op == MCSH_OP_NE    ||
    op == MCSH_OP_LT    ||
    op == MCSH_OP_GT    ||
    op == MCSH_OP_LE    ||
    op == MCSH_OP_GE    ||
    op == MCSH_OP_AND   ||
    op == MCSH_OP_OR    ||
    op == MCSH_OP_TERN  ||
    op == MCSH_OP_NEG   ||
    op == MCSH_OP_NOT   ||
    op == MCSH_OP_BXOR  ||
    op == MCSH_OP_POW   ||
    op == MCSH_OP_COMMA ||
    op == MCSH_OP_ASSIGN;
}

static inline bool eval_ternary(mcsh_vm* vm, mcsh_operator op,
                                list_array* operands, mcsh_value** output,
                                mcsh_status* status);


static bool
mcsh_expr_eval_op(mcsh_vm* vm, mcsh_expr* expr, mcsh_value** output,
                  mcsh_status* status)
{
  mcsh_logger* logger = &vm->logger;
  mcsh_operator op = expr->op;
  char t[64];
  op_to_string(t, op);
  LOG(MCSH_LOG_EVAL, MCSH_DEBUG, "eval_op: %s", t);
  mcsh_value* result = NULL;

  if (!is_math_op(op)) valgrind_fail_msg("unknown op: '%s'\n", t);

  if (op == MCSH_OP_TERN)
  {
    eval_ternary(vm, op, &expr->children, &result, status);
    PROPAGATE(status);
  }
  else if (op == MCSH_OP_NOT)
  {
    mcsh_expr* operand = expr->children.data[0];
    mcsh_value* value;
    mcsh_expr_eval(vm, operand, &value, status);
    PROPAGATE(status);
    RAISE_IF(operand->quoted, status, NULL, mcsh_expr_line,
             "mcsh.calc.type_error",
             "invalid operand for !: quoted string literal");
    // ! of zero is 1; ! of anything else is 0
    bool zero;
    if (value->type == MCSH_VALUE_FLOAT)
      zero = value->number == 0.0;
    else
    {
      int64_t i;
      mcsh_value_integer(value, &i);
      zero = i == 0;
    }
    result = mcsh_value_new_int(zero ? 1 : 0);
  }
  else if (op == MCSH_OP_NEG)
  {
    mcsh_expr* operand = expr->children.data[0];
    mcsh_value* value;
    mcsh_expr_eval(vm, operand, &value, status);
    PROPAGATE(status);
    RAISE_IF(operand->quoted, status, NULL, mcsh_expr_line,
             "mcsh.calc.type_error",
             "invalid operand for arithmetic: quoted string literal");
    if (value->type == MCSH_VALUE_FLOAT)
      result = mcsh_value_new_float(-value->number);
    else
    {
      int64_t i;
      mcsh_value_integer(value, &i);
      result = mcsh_value_new_int(-i);
    }
  }
  else
  {
    eval_binary(vm, op, &expr->children, &result, status);
    PROPAGATE(status);
  }

  if (output != NULL)
    *output = result;
  // Use maybe_assign()
  return true;
}

/** A builtin math function in the expr syntax.  Exactly one of f1/f2 is
    set, giving its arity.  All operate on and return floats via libm. */
typedef struct
{
  const char* name;
  double (*f1)(double);
  double (*f2)(double, double);
} math_fn;

static double math_min(double a, double b) { return a < b ? a : b; }
static double math_max(double a, double b) { return a > b ? a : b; }

static const math_fn math_fns[] =
{
  { "sqrt",  sqrt,  NULL },
  { "cbrt",  cbrt,  NULL },
  { "exp",   exp,   NULL },
  { "log",   log,   NULL },
  { "log2",  log2,  NULL },
  { "log10", log10, NULL },
  { "sin",   sin,   NULL },
  { "cos",   cos,   NULL },
  { "tan",   tan,   NULL },
  { "asin",  asin,  NULL },
  { "acos",  acos,  NULL },
  { "atan",  atan,  NULL },
  { "floor", floor, NULL },
  { "ceil",  ceil,  NULL },
  { "round", round, NULL },
  { "trunc", trunc, NULL },
  { "pow",   NULL,  pow   },
  { "atan2", NULL,  atan2 },
  { "hypot", NULL,  hypot },
  { "min",   NULL,  math_min },
  { "max",   NULL,  math_max },
  { NULL,    NULL,  NULL }
};

/** Attempt to evaluate a builtin math function by name.  On a name match,
    sets *handled=true and produces the result (or RAISEs on a bad arg
    count).  On no match, sets *handled=false and leaves output alone. */
static bool
math_call(mcsh_vm* vm, const char* name,
          mcsh_value** argv, size_t argc,
          mcsh_value** output, bool* handled, mcsh_status* status)
{
  *handled = false;

  // abs preserves the operand type (int stays int, float stays float).
  if (strcmp(name, "abs") == 0)
  {
    *handled = true;
    RAISE_IF(argc != 1, status, NULL, mcsh_expr_line,
             "mcsh.calc.arg_count",
             "math function 'abs' requires 1 argument, given %zi", argc);
    if (argv[0]->type == MCSH_VALUE_FLOAT)
      *output = mcsh_value_new_float(fabs(argv[0]->number));
    else
    {
      int64_t i;
      mcsh_value_integer(argv[0], &i);
      *output = mcsh_value_new_int(i < 0 ? -i : i);
    }
    return true;
  }

  for (const math_fn* m = math_fns; m->name != NULL; m++)
  {
    if (strcmp(name, m->name) != 0) continue;
    *handled = true;
    size_t want = (m->f1 != NULL) ? 1 : 2;
    RAISE_IF(argc != want, status, NULL, mcsh_expr_line,
             "mcsh.calc.arg_count",
             "math function '%s' requires %zi argument(s), given %zi",
             name, want, argc);
    double a, b, r;
    mcsh_to_float(&a, argv[0], status);
    PROPAGATE(status);
    if (want == 1)
      r = m->f1(a);
    else
    {
      mcsh_to_float(&b, argv[1], status);
      PROPAGATE(status);
      r = m->f2(a, b);
    }
    *output = mcsh_value_new_float(r);
    return true;
  }

  return true;
}

static bool
mcsh_expr_eval_call(mcsh_vm* vm, mcsh_expr* expr, mcsh_value** output,
                    mcsh_status* status)
{
  mcsh_logger* logger = &vm->logger;
  char* name = expr->children.data[0];
  size_t argc = expr->children.size - 1;
  LOG(MCSH_LOG_EVAL, MCSH_DEBUG, "eval_call: '%s' (%zi)", name, argc);

  // Evaluate each argument expression to a value.
  mcsh_value** argv = malloc_checked(sizeof(mcsh_value*) * (argc + 1));
  for (size_t i = 0; i < argc; i++)
  {
    mcsh_expr_eval(vm, expr->children.data[i+1], &argv[i], status);
    if (status->code == MCSH_EXCEPTION) { free(argv); return true; }
  }

  // First try the builtin math functions.
  bool handled = false;
  math_call(vm, name, argv, argc, output, &handled, status);
  if (status->code == MCSH_EXCEPTION) { free(argv); return true; }
  if (handled) { free(argv); return true; }

  // Not a math builtin: fall back to a user-defined function.
  mcsh_value* f;
  if (!mcsh_stack_search(logger, vm->stack.current, name, &f))
  {
    free(argv);
    RAISE(status, NULL, mcsh_expr_line, "mcsh.calc.unknown_function",
          "unknown function in expr: '%s'", name);
  }

  // mcsh_value_call() expects a list of mcsh_value* whose element 0 is
  // the function name, matching the normal command-dispatch convention.
  list_array A;
  list_array_init(&A, argc + 1);
  list_array_add(&A, mcsh_value_new_string(name));
  for (size_t i = 0; i < argc; i++)
    list_array_add(&A, argv[i]);

  mcsh_value_call(vm->main, f, &A, output, status);

  list_array_finalize(&A);
  free(argv);
  return true;
}

static inline bool eval_binary_raw(mcsh_operator op,
                                   int64_t int_left,
                                   int64_t int_right,
                                   int64_t* output);

static inline bool eval_binary_raw_float(mcsh_operator op,
                                         double float_left,
                                         double float_right,
                                         mcsh_value** output);

/** Coerce a value to double without requiring an mcsh_status --
    this calc-expression evaluation subsystem doesn't thread status
    through (mirrors mcsh_value_integer()'s no-status convention). */
static inline bool
value_to_double(const mcsh_value* value, double* output)
{
  char* p;
  *output = 0.0;
  switch (value->type)
  {
    case MCSH_VALUE_INT:
    case MCSH_VALUE_BOOL:
      *output = (double) value->integer;
      break;
    case MCSH_VALUE_FLOAT:
      *output = value->number;
      break;
    case MCSH_VALUE_STRING:
      errno = 0;
      *output = strtod(value->string, &p);
      if (value->string == p || errno != 0) return false;
      break;
    default:
      return false;
  }
  return true;
}

static inline bool
eval_binary(mcsh_vm* vm, mcsh_operator op, list_array* operands,
            mcsh_value** output, mcsh_status* status)
{
  // The comma operator (C-style): evaluate the left operand for its
  // effects only, then the right operand, whose value is the result.
  if (op == MCSH_OP_COMMA)
  {
    mcsh_expr_eval(vm, operands->data[0], NULL, status);
    PROPAGATE(status);
    mcsh_expr_eval(vm, operands->data[1], output, status);
    PROPAGATE(status);
    return true;
  }
  // Assignment: the target is a bare name; the value is also the result.
  // The name is set in the current frame, as with the = statement.
  if (op == MCSH_OP_ASSIGN)
  {
    mcsh_expr* target = operands->data[0];
    mcsh_value* value = NULL;
    mcsh_expr_eval(vm, operands->data[1], &value, status);
    PROPAGATE(status);
    mcsh_set_value(vm->main, target->children.data[0], value, status);
    PROPAGATE(status);
    maybe_assign(output, value);
    return true;
  }
  // char t[64];
  mcsh_expr* expr_left  = operands->data[0];
  mcsh_expr* expr_right = operands->data[1];
  mcsh_value* value_left;
  mcsh_value* value_right;
  mcsh_expr_eval(vm, expr_left, &value_left, status);
  PROPAGATE(status);
  // mcsh_to_string(&vm->logger, t, 64, value_left);

  mcsh_expr_eval(vm, expr_right, &value_right, status);
  PROPAGATE(status);
  // mcsh_to_string(logger, t, 64, value_right);

  RAISE_IF(expr_left->quoted || expr_right->quoted,
           status, NULL, mcsh_expr_line,
           "mcsh.calc.type_error",
           "invalid operand for arithmetic: quoted string literal");

  // %/, % and ^ have no float definition: always truncate to int for them,
  // even if an operand is float.
  bool use_float =
    op != MCSH_OP_IDIV && op != MCSH_OP_MOD && op != MCSH_OP_BXOR &&
    (value_left->type  == MCSH_VALUE_FLOAT ||
     value_right->type == MCSH_VALUE_FLOAT);

  // An integer power with a negative exponent is not an integer
  if (op == MCSH_OP_POW && !use_float)
  {
    int64_t e;
    mcsh_value_integer(value_right, &e);
    RAISE_IF(e < 0, status, NULL, mcsh_expr_line,
             "mcsh.calc.type_error",
             "integer ** needs a non-negative exponent");
  }

  if (use_float)
  {
    double float_left, float_right;
    value_to_double(value_left,  &float_left);
    value_to_double(value_right, &float_right);
    eval_binary_raw_float(op, float_left, float_right, output);
  }
  else
  {
    int64_t int_left, int_right, int_result;
    mcsh_value_integer(value_left,  &int_left);
    mcsh_value_integer(value_right, &int_right);
    eval_binary_raw(op, int_left, int_right, &int_result);
    *output = mcsh_value_new_int(int_result);
  }

  return true;
}

static inline bool
eval_binary_raw(mcsh_operator op,
                int64_t int_left, int64_t int_right,
                int64_t* output)
{
  int64_t result;
  switch (op)
  {
    case MCSH_OP_PLUS:
      result = int_left + int_right;
      break;
    case MCSH_OP_MINUS:
      result = int_left - int_right;
      break;
    case MCSH_OP_MULT:
      result = int_left * int_right;
      break;
    case MCSH_OP_DIV:
      valgrind_assert_msg(int_right != 0, "mcc: ZERO DIVIDE (/)");
      result = int_left / int_right;
      break;
    case MCSH_OP_IDIV:
      valgrind_assert_msg(int_right != 0, "mcc: ZERO DIVIDE (%/)");
      result = int_left / int_right;
      break;
    case MCSH_OP_MOD:
      valgrind_assert_msg(int_right != 0, "mcc: ZERO DIVIDE (%)");
      result = int_left % int_right;
      /* printf("MOD %"PRId64" %% %"PRId64" -> %"PRId64"\n", */
      /*        int_left, int_right, result); */
      break;
    case MCSH_OP_EQ:
      result = int_left == int_right;
      break;
    case MCSH_OP_NE:
      result = int_left != int_right;
      break;
    case MCSH_OP_LT:
      result = int_left < int_right;
      break;
    case MCSH_OP_GT:
      result = int_left > int_right;
      break;
    case MCSH_OP_LE:
      result = int_left <= int_right;
      break;
    case MCSH_OP_GE:
      result = int_left >= int_right;
      break;
    case MCSH_OP_AND:
      result = int_left && int_right;
      break;
    case MCSH_OP_OR:
      result = int_left || int_right;
      break;
    case MCSH_OP_BXOR:
      result = int_left ^ int_right;
      break;
    case MCSH_OP_POW:
      result = 1;
      for (int64_t k = 0; k < int_right; k++)
        result *= int_left;
      break;
    default:
      valgrind_fail_msg("bad op: %i\n", op);
  }
  *output = result;
  return true;
}

static inline bool
eval_binary_raw_float(mcsh_operator op,
                      double float_left, double float_right,
                      mcsh_value** output)
{
  switch (op)
  {
    case MCSH_OP_PLUS:
      *output = mcsh_value_new_float(float_left + float_right);
      break;
    case MCSH_OP_MINUS:
      *output = mcsh_value_new_float(float_left - float_right);
      break;
    case MCSH_OP_MULT:
      *output = mcsh_value_new_float(float_left * float_right);
      break;
    case MCSH_OP_DIV:
      valgrind_assert_msg(float_right != 0, "mcc: ZERO DIVIDE (/)");
      *output = mcsh_value_new_float(float_left / float_right);
      break;
    case MCSH_OP_POW:
      *output = mcsh_value_new_float(pow(float_left, float_right));
      break;
    case MCSH_OP_EQ:
      *output = mcsh_value_new_int(float_left == float_right);
      break;
    case MCSH_OP_NE:
      *output = mcsh_value_new_int(float_left != float_right);
      break;
    case MCSH_OP_LT:
      *output = mcsh_value_new_int(float_left < float_right);
      break;
    case MCSH_OP_GT:
      *output = mcsh_value_new_int(float_left > float_right);
      break;
    case MCSH_OP_LE:
      *output = mcsh_value_new_int(float_left <= float_right);
      break;
    case MCSH_OP_GE:
      *output = mcsh_value_new_int(float_left >= float_right);
      break;
    case MCSH_OP_AND:
      *output = mcsh_value_new_int(float_left && float_right);
      break;
    case MCSH_OP_OR:
      *output = mcsh_value_new_int(float_left || float_right);
      break;
    default:
      valgrind_fail_msg("bad float op: %i\n", op);
  }
  return true;
}

static inline bool
eval_ternary(mcsh_vm* vm, mcsh_operator op, list_array* operands,
             mcsh_value** output, mcsh_status* status)
{
  valgrind_assert(op == MCSH_OP_TERN);
  mcsh_value* value_condition;
  mcsh_value* value_left;
  mcsh_value* value_right;
  mcsh_expr_eval(vm, operands->data[0], &value_condition, status);
  PROPAGATE(status);
  mcsh_expr_eval(vm, operands->data[1], &value_left, status);
  PROPAGATE(status);
  mcsh_expr_eval(vm, operands->data[2], &value_right, status);
  PROPAGATE(status);

  int64_t int_condition;
  mcsh_value_integer(value_condition, &int_condition);

  // Preserve the selected branch's own type (int/float/string) rather
  // than forcing both branches through int64.
  *output = int_condition ? value_left : value_right;
  return true;
}

bool
mcsh_value_integer(mcsh_value* value, int64_t* output)
{
  char* p;
  switch (value->type)
  {
    case MCSH_VALUE_INT:
    case MCSH_VALUE_BOOL:
    {
      *output = value->integer;
      break;
    }
    case MCSH_VALUE_FLOAT:
    {
      *output = (int64_t) value->number;
      break;
    }
    case MCSH_VALUE_STRING:
    {
      // printf("value_integer(): convert from string\n");
      errno = 0;
      int64_t result = strtod(value->string, &p);
      if (value->string == p || errno != 0)
      {
        printf("invalid integer: '%s'\n", value->string);
        // See exception handling in to_float() below
        return false;
      }
      *output = result;
      break;
    }
    default:
    {
      return false;
    }
  }
  return true;
}

bool
mcsh_to_float(double* result, const mcsh_value* value,
              mcsh_status* status)
{
  int n;
  float f = 0;
  switch (value->type)
  {
    case MCSH_VALUE_INT:
    {
      *result = (double) value->integer;
      break;
    }
    case MCSH_VALUE_FLOAT:
    {
      *result = value->number;
      break;
    }
    case MCSH_VALUE_STRING:
    {
      // printf("to_float(): convert from string\n");
      errno = 0;
      n = sscanf(value->string, "%f", &f);
      *result = f;
      if (n != 1)
      {
        mcsh_raise(status, NULL, 0, "mcsh.number_format",
                   "could not parse float: '%s'", value->string);
      }
      break;
    }
    default:
    {
      return false;
    }
  }
  return true;
}

void
mcsh_expr_token(const char* token)
{
  printf("mcsh_expr_token(%s)\n", token);
}

void
mcsh_expr_end()
{
  printf("mcsh_expr_end()\n");
}

void
mcsh_expr_op(const char* op_string)
{
  printf("mcsh_expr_op(%s)\n", op_string);
}

static inline mcsh_expr*
mcsh_expr_construct(mcsh_expr_type type, size_t size)
{
  mcsh_expr* expr = malloc_checked(sizeof(*expr));
  expr->type = type;
  expr->quoted = false;
  list_array_init(&expr->children, size);
  return expr;
}

static inline mcsh_expr*
mcsh_expr_construct_token(char* text, bool quoted)
{
  mcsh_expr* expr = mcsh_expr_construct(MCSH_EXPR_TYPE_TOKEN, 1);
  expr->op = MCSH_OP_IDENTITY;
  expr->quoted = quoted;
  list_array_add(&expr->children, strdup(text));
  // printf("expr_construct_token: '%s'\n", text);
  // printf("TOKEN c: '%s'\n", (char*) expr->children.data[0]);
  return expr;
}

static inline mcsh_expr*
mcsh_expr_construct_stmts(void)
{
  mcsh_expr* expr = mcsh_expr_construct(MCSH_EXPR_TYPE_STMTS, 1);
  expr->op = MCSH_OP_STMTS;
  return expr;
}

static inline mcsh_expr*
mcsh_expr_construct_op(mcsh_operator op)
{
  mcsh_expr* expr = mcsh_expr_construct(MCSH_EXPR_TYPE_OP, 2);
  expr->op = op;
  // printf("expr_construct_op(): %p\n", expr);
  return expr;
}

static inline mcsh_expr*
mcsh_expr_construct_call(char* name)
{
  mcsh_expr* expr = mcsh_expr_construct(MCSH_EXPR_TYPE_CALL, 2);
  expr->op = MCSH_OP_IDENTITY;
  list_array_add(&expr->children, strdup(name));
  return expr;
}

static inline void op_to_expr(list_array* ops_node,
                              list_array* ops_expr,
                              int count);

void
mcsh_node_to_expr(mcsh_node* node, mcsh_expr** output)
{
  if (node == NULL)
  {
    // Input was the empty string
    *output = NULL;
    return;
  }
  mcsh_expr* expr;
  mcsh_expr* expr_left;
  mcsh_expr* expr_right;
  mcsh_node* node_left;
  mcsh_node* node_right;
  mcsh_operator* op;

  // printf("node_to_expr() ...\n");
  switch (node->type)
  {
    case MCSH_NODE_TYPE_TOKEN:
      expr = mcsh_expr_construct_token(node->children.data[0],
                                       node->quoted);
      break;
    case MCSH_NODE_TYPE_PAIR:
      expr = mcsh_expr_construct_stmts();
      // printf("children: %zi\n", node->children.size);
      node_left  = node->children.data[0];
      node_right = node->children.data[1];
      mcsh_node_to_expr(node_left,  &expr_left);
      mcsh_node_to_expr(node_right, &expr_right);
      if (expr_left != NULL)
      {
        if (expr_left->type == MCSH_EXPR_TYPE_STMTS)
        {
          // printf("stmts on left\n");
          for (size_t i = 0; i < expr_left->children.size; i++)
            list_array_add(&expr->children,
                           expr_left->children.data[i]);
        }
        else
          list_array_add(&expr->children, expr_left);
        }
      if (expr_right != NULL)
        list_array_add(&expr->children, expr_right);
      // printf("new expr stmts: %p %zi\n", expr, expr->children.size);
      break;
    case MCSH_NODE_TYPE_OP:
      op = node->children.data[0];
      expr = mcsh_expr_construct_op(*op);
      if (*op == MCSH_OP_TERN)
      {
        op_to_expr(&node->children, &expr->children, 3);
      }
      else
      {
        op_to_expr(&node->children, &expr->children, 2);
      }
      break;
    case MCSH_NODE_TYPE_CALL:
      // children[0] is the function name; the rest are argument nodes.
      expr = mcsh_expr_construct_call(node->children.data[0]);
      for (size_t i = 1; i < node->children.size; i++)
      {
        mcsh_expr* arg;
        mcsh_node_to_expr(node->children.data[i], &arg);
        list_array_add(&expr->children, arg);
      }
      break;
    default:
      valgrind_fail_msg("node to expr: illegal type: %i\n",
                        node->type);
      expr = NULL; // suppress uninitialized warning
  }
  *output = expr;
}

static inline void
op_to_expr(list_array* ops_node, list_array* ops_expr, int count)
{
  mcsh_expr* expr;
  for (int i = 1; i <= count; i++)
  {
    mcsh_node_to_expr(ops_node->data[i],  &expr);
    list_array_add(ops_expr, expr);
  }
}

void
mcsh_expr_print(mcsh_expr* expr, int indent)
{
  if (expr == NULL)
  {
    printf("  NULL\n");
    return;
  }

  switch (expr->type)
  {
    case MCSH_EXPR_TYPE_TOKEN:
      // printf("TOKENp: %p\n", expr);
      print_spaces(indent);
      printf("  TOKEN: '%s'\n", (char*) expr->children.data[0]);
      break;
    case MCSH_EXPR_TYPE_OP:
      printf("OPCODE: %i\n", expr->op);
      print_spaces(indent);
      mcsh_expr* left = expr->children.data[0];
      // printf("left: %p\n", left);
      mcsh_expr_print(left, indent+2);
      mcsh_expr_print(expr->children.data[1], indent+2);
      break;
    case MCSH_EXPR_TYPE_STMTS:
      printf("  STMTS\n");
      for (size_t i = 0; i < expr->children.size; i++)
        mcsh_expr_print(expr->children.data[i], indent+2);
      break;
    case MCSH_EXPR_TYPE_CALL:
      print_spaces(indent);
      printf("  CALL: '%s'\n", (char*) expr->children.data[0]);
      for (size_t i = 1; i < expr->children.size; i++)
        mcsh_expr_print(expr->children.data[i], indent+2);
      break;
    default:
      valgrind_fail();
  }
}

static inline unsigned int
mcsh_strfromd(char* restrict str, size_t n, double fp)
{
  unsigned int result;
#ifdef HAVE_STRFROMD
  result = strfromd(str, n, "%.15g", fp);
#else
  // strfromd() is not in Cygwin
  result = snprintf(str, n, "%.15g", fp);
#endif
  valgrind_assert(result < n);
  // Ensure the text is unambiguously a float on re-parse (e.g. by
  // builtin_expr's stringify-then-reparse round trip): %g drops the
  // decimal point for whole numbers (5.0 -> "5"), which would otherwise
  // be misread back as an integer.
  if (strpbrk(str, ".eEnN") == NULL)
  {
    valgrind_assert(result + 2 < n);
    strcat(str, ".0");
    result += 2;
  }
  return result;
}

size_t
mcsh_to_string(mcsh_logger* logger,
               char* result, size_t max, const mcsh_value* value)
{
  size_t actual = 0;
  valgrind_assert_msg(value != NULL, "value == NULL");
  // printf("result from: %p %p %i\n",
  //      value, value->function, value->type);
  buffer B;
  switch (value->type)
  {
    case MCSH_VALUE_NULL:
      actual = snprintf(result, max, "(NULL)");
      break;
    case MCSH_VALUE_STRING:
      actual = snprintf(result, max, "%s", value->string);
      break;
    case MCSH_VALUE_INT:
      actual = snprintf(result, max, "%"PRId64, value->integer);
      break;
    case MCSH_VALUE_BOOL:
      actual = snprintf(result, max, "%s",
                        value->integer ? "true" : "false");
      break;
    case MCSH_VALUE_FLOAT:
      actual = mcsh_strfromd(result, max, value->number);
      break;
    case MCSH_VALUE_BLOCK:
      actual = snprintf(result, max, "(BLOCK)");
      break;
    case MCSH_VALUE_FUNCTION:
      // printf("MCSH_VALUE_FUNCTION\n");
      actual = snprintf(result, max, "function:%s()",
                        value->function->name);
      break;
    case MCSH_VALUE_LINK:
      actual = snprintf(result, max, "(LINK)");
      break;
    case MCSH_VALUE_LIST:
      buffer_init(&B, 64);
      mcsh_value_buffer(logger, value, &B);
      valgrind_assert(B.length < max);
      strcpy(result, B.data);
      buffer_finalize(&B);
      break;
    case MCSH_VALUE_TABLE:
      actual = sprintf(result, "table:size=%i", value->table->size);
      break;
    case MCSH_VALUE_MODULE:
      actual = sprintf(result, "(MODULE)");
      break;
    case MCSH_VALUE_ACTIVATION:
      actual = sprintf(result, "(ACTIVATION)");
      break;
    default:
      valgrind_fail_msg("mcsh_to_string: unknown value type: %i\n",
                        value->type);
  }
  valgrind_assert(actual < max);
  return actual;
}

bool
mcsh_value_buffer(mcsh_logger* logger, const mcsh_value* value,
                  buffer* output)
{
  size_t actual = 0;
  valgrind_assert_msg(value != NULL, "value == NULL");
  // printf("result from: %p %p %i\n",
  //      value, value->function, value->type);
  char t[64];
  switch (value->type)
  {
    case MCSH_VALUE_NULL:
      buffer_cat(output, "(NULL)");
      break;
    case MCSH_VALUE_STRING:
      buffer_cat(output, value->string);
      break;
    case MCSH_VALUE_INT:
      actual = sprintf(t, "%"PRId64, value->integer);
      buffer_cat(output, t);
      break;
    case MCSH_VALUE_BOOL:
      buffer_cat(output, value->integer ? "true" : "false");
      break;
    case MCSH_VALUE_FLOAT:
      actual = mcsh_strfromd(t, 64, value->number);
      buffer_cat(output, t);
      break;
    case MCSH_VALUE_FUNCTION:
      buffer_catv(output, "function:%s()", value->function->name);
      break;
    case MCSH_VALUE_LINK:
      buffer_cat(output, "(LINK)");
      break;
    case MCSH_VALUE_LIST:
      mcsh_join_list_to_buffer(logger, value->list, ",", output);
      break;
    case MCSH_VALUE_TABLE:
      mcsh_join_table_to_buffer(logger, value->table, ",", output);
      break;
    default:
      valgrind_fail_msg("mcsh_value_buffer: unknown value type: %i\n",
                        value->type);
  }
  return actual;
}

bool
mcsh_code_name(mcsh_code code, char* output)
{
  switch (code)
  {
    case MCSH_OK:        strcpy(output, "OK"       );  break;
    case MCSH_RETURN:    strcpy(output, "RETURN"   );  break;
    case MCSH_BREAK:     strcpy(output, "BREAK"    );  break;
    case MCSH_CONTINUE:  strcpy(output, "CONTINUE" );  break;
    case MCSH_EXIT:      strcpy(output, "EXIT"     );  break;
    case MCSH_EXCEPTION: strcpy(output, "EXCEPTION");  break;
    default:
      valgrind_fail_msg("bad code: %i\n", code);
  }
  return true;
}

static bool type_names_initialized = false;
static lookup_entry type_names[MCSH_TYPE_COUNT];

static inline void
value_names_init(void)
{
  if (type_names_initialized) return;

  // Sync this with mcsh.h enum mcsh_value_type
  lookup_entry L[MCSH_TYPE_COUNT] =
    {{MCSH_VALUE_NULL,       "NULL"      },
     {MCSH_VALUE_STRING,     "string"    },
     {MCSH_VALUE_INT,        "int"       },
     {MCSH_VALUE_FLOAT,      "float"     },
     {MCSH_VALUE_LIST,       "list"      },
     {MCSH_VALUE_TABLE,      "table"     },
     {MCSH_VALUE_BLOCK,      "block"     },
     {MCSH_VALUE_FUNCTION,   "function"  },
     {MCSH_VALUE_MODULE,     "module"    },
     {MCSH_VALUE_LINK,       "link"      },
     {MCSH_VALUE_ACTIVATION, "activation"},
     {MCSH_VALUE_BOOL,       "bool"      },
     {MCSH_VALUE_ANY,        "any"       },
     lookup_sentinel
    };

  for (int i = 0; i < MCSH_TYPE_COUNT; i++)
  {
    type_names[i] = L[i];
  }
}

bool
mcsh_value_type_name(mcsh_value_type type, char* output)
{
  value_names_init();
  char* result = lookup_by_code(type_names, type);
  valgrind_assert_msg(result != NULL, "bad type: %i\n", type);
  strcpy(output, result);
  return true;
}

bool
mcsh_value_type_code(char* name, mcsh_value_type* type)
/** Look up a type by name, e.g. "int".  Returns false, leaving *type
    unchanged, if the name is not a type (NULL is not a usable type). */
{
  value_names_init();
  int result = lookup_by_text(type_names, name);
  if (result <= 0) return false;
  *type = result;
  return true;
}

void
mcsh_expr_finalize(mcsh_expr* expr)
{
  if (expr == NULL) return;
}

void
mcsh_node_free(mcsh_node* node, int lvl)
{
  switch (node->type)
  {
    case MCSH_NODE_TYPE_TOKEN:
      free(node->children.data[0]);
      break;
    default:
      for (size_t i = 0; i < node->children.size; i++)
      {
        if (node->children.data[i] == NULL)
          continue;
        mcsh_node_free(node->children.data[i], lvl+1);
      }
  }
  list_array_finalize(&node->children);
  free(node);
}

void
mcsh_final_status(bool result, mcsh_status* status, int* exit_status)
{
  if (! result)
  {
    printf("mcsh: internal error!\n");
    exit(EXIT_FAILURE);
  }
  switch (status->code)
  {
    case MCSH_PROTO: break;
    case MCSH_OK:    break;

    case MCSH_EXCEPTION:
    {
      printf("mcsh: unhandled exception!\n");
      *exit_status = EXIT_FAILURE;
      printf("mcsh: exception tag:  %s\n", status->exception->tag);
      printf("mcsh: exception text: %s\n", status->exception->text);
      mcsh_exception_free(status->exception);
      break;
    }
    case MCSH_EXIT:
    {
      *exit_status = status->value->integer;
      mcsh_log(&mcsh.logger, MCSH_LOG_SYSTEM, MCSH_DEBUG,
               "exit status handled: code=%i", *exit_status);
      break;
    }
    default:
    {
      printf("mcsh: weird exit case: %i\n", status->code);
    }
  }
}

/** The type name of a value, for error messages */
static const char*
fmt_kind(mcsh_value* v)
{
  static char t[64];
  mcsh_value_type_name(v->type, t);
  return t;
}

bool
mcsh_format(mcsh_logger* logger, const char* format,
            mcsh_value** args, size_t nargs,
            buffer* out, mcsh_status* status)
{
  size_t next = 0;
  const char* p = format;
  while (*p != '\0')
  {
    // Escapes in the format string: \n \t \\ \"
    if (*p == '\\' && p[1] != '\0')
    {
      switch (p[1])
      {
        case 'n':  buffer_catc(out, '\n'); break;
        case 't':  buffer_catc(out, '\t'); break;
        case '\\': buffer_catc(out, '\\'); break;
        case '"':  buffer_catc(out, '"');  break;
        default:
          buffer_catc(out, '\\');
          buffer_catc(out, p[1]);
      }
      p += 2;
      continue;
    }
    if (*p != '%')
    {
      buffer_catc(out, *p);
      p++;
      continue;
    }
    p++;
    if (*p == '%')
    {
      buffer_catc(out, '%');
      p++;
      continue;
    }
    // The conversion spec: %, then flags, width and precision
    char spec[32];
    size_t n = 0;
    spec[n++] = '%';
    while (*p != '\0' && strchr("-+ #0123456789.", *p) != NULL)
    {
      if (n >= sizeof(spec) - 4)
      {
        mcsh_raise(status, NULL, 0, "mcsh.format",
                   "format: conversion specification too long");
        return true;
      }
      spec[n++] = *p++;
    }
    spec[n] = '\0';
    if (*p == '\0')
    {
      mcsh_raise(status, NULL, 0, "mcsh.format",
                 "format: incomplete conversion at end of format");
      return true;
    }
    char conv = *p++;
    if (next >= nargs)
    {
      mcsh_raise(status, NULL, 0, "mcsh.format",
                 "format: not enough arguments");
      return true;
    }
    mcsh_value* v = args[next++];

    char f[40];
    char* text = NULL;
    int len = 0;
    switch (conv)
    {
      case 'd': case 'i': case 'u': case 'x': case 'X': case 'o':
        if (v->type != MCSH_VALUE_INT && v->type != MCSH_VALUE_BOOL)
        {
          mcsh_raise(status, NULL, 0, "mcsh.format",
                     "format: %%%c needs an int, given a %s",
                     conv, fmt_kind(v));
          return true;
        }
        snprintf(f, sizeof(f), "%sll%c", spec, conv);
        if (conv == 'd' || conv == 'i')
        {
          len = snprintf(NULL, 0, f, (long long) v->integer);
          text = malloc(len + 1);
          snprintf(text, len + 1, f, (long long) v->integer);
        }
        else
        {
          len = snprintf(NULL, 0, f, (unsigned long long) v->integer);
          text = malloc(len + 1);
          snprintf(text, len + 1, f, (unsigned long long) v->integer);
        }
        break;
      case 'c':
        if (v->type != MCSH_VALUE_INT && v->type != MCSH_VALUE_BOOL)
        {
          mcsh_raise(status, NULL, 0, "mcsh.format",
                     "format: %%c needs an int, given a %s", fmt_kind(v));
          return true;
        }
        snprintf(f, sizeof(f), "%sc", spec);
        len = snprintf(NULL, 0, f, (int) v->integer);
        text = malloc(len + 1);
        snprintf(text, len + 1, f, (int) v->integer);
        break;
      case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
      {
        double d;
        if (v->type == MCSH_VALUE_FLOAT)
          d = v->number;
        else if (v->type == MCSH_VALUE_INT)
          d = (double) v->integer;
        else
        {
          mcsh_raise(status, NULL, 0, "mcsh.format",
                     "format: %%%c needs a number, given a %s",
                     conv, fmt_kind(v));
          return true;
        }
        snprintf(f, sizeof(f), "%s%c", spec, conv);
        len = snprintf(NULL, 0, f, d);
        text = malloc(len + 1);
        snprintf(text, len + 1, f, d);
        break;
      }
      case 's':
      {
        // Any value, as its text
        buffer B;
        buffer_init(&B, 64);
        mcsh_value_buffer(logger, v, &B);
        snprintf(f, sizeof(f), "%ss", spec);
        len = snprintf(NULL, 0, f, B.data);
        text = malloc(len + 1);
        snprintf(text, len + 1, f, B.data);
        buffer_finalize(&B);
        break;
      }
      default:
        mcsh_raise(status, NULL, 0, "mcsh.format",
                   "format: unknown conversion: %%%c", conv);
        return true;
    }
    buffer_cat(out, text);
    free(text);
  }
  if (next < nargs)
  {
    mcsh_raise(status, NULL, 0, "mcsh.format",
               "format: too many arguments");
    return true;
  }
  return true;
}
