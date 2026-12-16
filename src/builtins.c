
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <string.h>
#include <libgen.h>

#include "builtins.h"

#include "exceptions.h"
#include "list_i.h"
#include "lookup.h"
#include "table.h"
#include "strmap.h"
#include "strlcpyj.h"
#include "util-string.h"
#include "util.h"

#include "mcsh-iface.h"
#include "mcsh-sys.h"

static void builtins_add(void);

/** Builtin-Bundle: The arguments to all builtins */
typedef struct
{
  mcsh_module* module;
  // List of mcsh_value* .  Index 0 is the called builtin name.
  list_array* args;
  /// Documentation for each entry of args (NULL entries have none), or
  /// NULL if the call has no token documentation
  char** docs;
  mcsh_value** output;
  mcsh_status* status;
} mcsh_bb;

void
mcsh_builtins_init()
{
  mcsh.builtins = table_create(128);
  builtins_add();
}

bool
mcsh_builtins_has(const char* symbol)
{
  return table_contains(mcsh.builtins, symbol);
}

static inline void
bb_init(mcsh_bb* bb, mcsh_module* module, list_array* args,
        mcsh_value** output, mcsh_status* status)
{
  bb->module = module;
  bb->args   = args;
  bb->output = output;
  bb->status = status;
}

bool
mcsh_builtins_execute(mcsh_module* module, list_array* args,
                      char** docs,
                      mcsh_value** output, mcsh_status* status)
{
  mcsh_logger* logger = &module->vm->logger;

  mcsh_value* command_value = args->data[0];
  char* command = command_value->string;

  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_execute: '%s' ...", command);

  void* p;
  bool b = table_search(mcsh.builtins, command, &p);
  valgrind_assert(b);
  valgrind_assert(p);
  bool (*builtin)(mcsh_bb*) = p;
  mcsh_bb bb;
  bb_init(&bb, module, args, output, status);
  bb.docs = docs;

  bool rc = builtin(&bb);

  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_execute: '%s' done.", command);
  return rc;
}

/** Maximal length of builtin name including subcommands */
static size_t MAX_COMMAND = 128;

/** Ensure command has argument-count count
    Note that the count is w/o the command itself
 */
#define EXCEPTION_ARGC_EQ(required)                    \
  do {                                                 \
    int given = bb->args->size - 1;                    \
    if (required != given)                             \
    {                                                  \
      mcsh_value* _v = bb->args->data[0];              \
      char* _s = _v->string;                           \
      mcsh_exception_invalid_argc(bb->status, _s,      \
                                  required, given);    \
      return true;                                     \
    } } while (0);

/** Ensure subcommand has argument-count count */
#define EXCEPTION_SUBARGC_EQ(subcommand, required)        \
  do {                                                    \
    int given = bb->args->size - 1;                       \
    if (required != given)                                \
    {                                                     \
      char t[MAX_COMMAND];                                \
      mcsh_value* _v = bb->args->data[0];                 \
      size_t n = strlcpyj(t, _v->string, MAX_COMMAND);     \
      t[n] = ' ';                                         \
      strcpy(&t[n+1], subcommand);                        \
      mcsh_exception_invalid_argc(bb->status, t,          \
                                  required, given);       \
      return true;                                        \
    } } while (0);

#define EXCEPTION_ARGC_GE(required)                \
  do {                                             \
    int given = bb->args->size - 1;                \
    if (required > given)                          \
    {                                              \
      mcsh_value* _v = bb->args->data[0];          \
      char* _s = _v->string;                       \
      mcsh_exception_toofew_argc(bb->status, _s,   \
                                 required, given); \
      return true;                                 \
    } } while (0);

#define EXCEPTION_SUBARG_TYPE(subcommand, _value, required, index) \
  do {                                                             \
    if ((_value->type != required))                                \
    {                                                              \
      char t[MAX_COMMAND];                                         \
      mcsh_value* _v = bb->args->data[0];                          \
      size_t n = strlcpyj(t, _v->string, MAX_COMMAND);              \
      t[n+1] = ' ';                                                \
      strcpy(&t[n+2], subcommand);                                 \
      mcsh_exception_invalid_type(bb->status,                      \
                                  t,                               \
                                  _value, required,                \
                                  index);                          \
      return true;                                                 \
    } } while (0);

static bool
builtin_noop(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_noop: (%zi)", bb->args->size);

  maybe_assign(bb->output, &mcsh_null);
  return true;
}

static bool
builtin_open(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_open: (%zi)", bb->args->size);

  mcsh_value* value_filename = NULL;
  mcsh_value* value_mode     = NULL;
  char* filename;
  char* mode = "r";
  switch (bb->args->size)
  {
    case 1:
      valgrind_fail();
      break;
    case 2:
      value_filename = bb->args->data[1];
      break;
    case 3:
      value_filename = bb->args->data[1];
      value_mode     = bb->args->data[2];
      break;
    default:
      valgrind_fail();
  }
  TYPE_CHECK(value_filename, MCSH_VALUE_STRING, bb->status,
             "open", 1, "must be filename");
  filename = value_filename->string;
  if (value_mode != NULL)
  {
    TYPE_CHECK(value_mode,     MCSH_VALUE_STRING, bb->status,
               "open", 2, "must be filename");
    mode = value_mode->string;
  }

  FILE* fp = fopen(filename, mode);
  if (fp == NULL)
    RAISE(bb->status, NULL, 0, "mcsh.io", "could not open: '%s': %s",
          filename, strerror(errno));
  int64_t fp_int = (int64_t) fp;
  mcsh_value* result = mcsh_value_new_int(fp_int);
  maybe_assign(bb->output, result);
  return true;
}

static bool
get_fp(mcsh_bb* bb, mcsh_value* value,
       const char* name, int index, FILE** output)
{
  TYPE_CHECK(value, MCSH_VALUE_INT, bb->status, name, index,
             "%s requires a file pointer from open", name);
  *output = (FILE*) value->integer;
  return true;
}

static bool
builtin_close(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_close: (%zi)", bb->args->size);
  EXCEPTION_ARGC_EQ(1);

  mcsh_value* value = bb->args->data[1];

  FILE* fp = NULL;
  get_fp(bb, value, "close", 1, &fp);
  PROPAGATE(bb->status);

  int rc = fclose(fp);
  if (rc < 0)
    RAISE(bb->status, NULL, 0, "mcsh.io", "Could not close: %s",
          strerror(errno));

  maybe_assign(bb->output, &mcsh_null);
  return true;
}

static bool
do_write(mcsh_bb* bb, FILE* fp, size_t offset)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  buffer B;
  buffer_init(&B, bb->args->size * 8);

  if (bb->args->size > 1)
  {
    size_t i = offset;
    for ( ; i < bb->args->size - 1; i++)
    {
      mcsh_value* value = bb->args->data[i];
      mcsh_resolve(value);
      // printf("type: %i\n", value->type);
      mcsh_value_buffer(logger, value, &B);
      buffer_catc(&B, ' ');
    }
    mcsh_value* value = bb->args->data[i];
    mcsh_resolve(value);
    mcsh_value_buffer(logger, value, &B);
  }
  else
    B.data[0] = '\0';

  size_t count = fprintf(fp, "%s\n", B.data);
  mcsh_value* result = mcsh_value_new_int(count);
  maybe_assign(bb->output, result);
  buffer_finalize(&B);
  return true;
}

static bool
builtin_print(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
       "builtin_print: (%zi)", bb->args->size);
  do_write(bb, stdout, 1);
  return true;
}

static bool
builtin_write(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_write: (%zi)", bb->args->size);

  EXCEPTION_ARGC_GE(1);
  mcsh_value* value = bb->args->data[1];

  FILE* fp = NULL;
  get_fp(bb, value, "write", 1, &fp);
  PROPAGATE(bb->status);

  do_write(bb, fp, 2);

  return true;
}

static mcsh_value* read_rl(mcsh_bb* bb);
static mcsh_value* read_fgets(mcsh_bb* bb, FILE* fp);

static bool
builtin_read(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_read: (%zi)", bb->args->size);

  mcsh_value* value = NULL;
  switch (bb->args->size)
  {
    case 1:
      break;
    case 2:
      value = bb->args->data[1];
      break;
    default:
      RAISE(bb->status, NULL, 0,
            "mcsh.args", "too many args to read");
      break;
  }

  FILE* fp = NULL;
  if (value == NULL)
    fp = stdin;
  else
    get_fp(bb, value, "read", 1, &fp);
  PROPAGATE(bb->status);

  mcsh_value* result;
  if (isatty(fileno(fp)) && isatty(STDOUT_FILENO))
    result = read_rl(bb);
  else
    result = read_fgets(bb, fp);

  maybe_assign(bb->output, result);
  return true;
}

/** < : read a line from standard input.  Takes no handle; use << for a
    file. */
static bool
builtin_read_stdin(mcsh_bb* bb)
{
  if (bb->args->size > 1)
  {
    RAISE(bb->status, NULL, 0, "mcsh.args",
          "< reads standard input and takes no handle; use <<");
    return true;
  }
  return builtin_read(bb);
}

static mcsh_value*
read_rl(mcsh_bb* bb)
{
  char* text;
  mcsh_iface_get("", &text);

  mcsh_value* result = mcsh_value_new_string(trim_right(text));
  free(text);
  return result;
}

static mcsh_value*
read_fgets(mcsh_bb* bb, FILE* fp)
{
  char text[4096];
  char* s = fgets(text, 4096, fp);
  mcsh_value* result;
  if (s == NULL)
    result = &mcsh_null;
  else
    result = mcsh_value_new_string(trim_right(text));
  return result;
}

static bool
builtin_flush(mcsh_bb* bb)
{
  fflush(NULL);
  maybe_assign(bb->output, &mcsh_null);
  return true;
}

static bool
builtin_type(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(1);
  mcsh_value* value = bb->args->data[1];
  char t[64];
  mcsh_value_type_name(value->type, t);
  mcsh_value* result =
    mcsh_value_new_string(t);
  maybe_assign(bb->output, result);
  return true;
}

static bool builtin_as_int(mcsh_bb* bb);

static bool
builtin_as(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(2);
  mcsh_value* subcommand = bb->args->data[1];
  bool rc = true;
  if (strcmp(subcommand->string, "int") == 0)
  {
    rc = builtin_as_int(bb);
  }
  else
  {
    RAISE(bb->status, NULL, 0, "mcsh.invalid_arguments",
          "unknown subcommand in builtin 'as': '%s'",
          subcommand->string);
  }
  return rc;
}

static bool
builtin_as_int(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  mcsh_value* value = bb->args->data[2];
  mcsh_resolve(value);
  // An integer is already an int: converting it gives the same value
  if (value->type == MCSH_VALUE_INT)
  {
    maybe_assign(bb->output, mcsh_value_new_int(value->integer));
    return true;
  }
  EXCEPTION_SUBARG_TYPE("int", value, MCSH_VALUE_STRING, 2);
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_as_int: '%s'", value->string);
  errno = 0;
  char* p;
  long i = strtol(value->string, &p, 10);
  RAISE_IF(p == value->string || errno != 0,
           bb->status, NULL, 0,
           "mcsh.invalid_numeral",
           "could not apply 'as int' to '%s'", value->string);
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "as int result: %li", i);
  mcsh_value* result = mcsh_value_new_int(i);
  maybe_assign(bb->output, result);
  return true;
}

static bool builtin_string_encode(mcsh_bb* bb);
static bool builtin_string_decode(mcsh_bb* bb);
static bool builtin_string_equal(mcsh_bb* bb);

static bool
builtin_string(mcsh_bb* bb)
{
  if (bb->args->size <= 1)
  {
    mcsh_raise(bb->status, NULL, 0,
               "mcsh.exception.invalid_arguments",
               "string: requires a subcommand");
    return true;
  }

  mcsh_value* subcommand = bb->args->data[1];
  valgrind_assert(subcommand->type == MCSH_VALUE_STRING);
  bool rc = true;
  mcsh_log(&bb->module->vm->logger, MCSH_LOG_BUILTIN, MCSH_INFO,
           "subcommand: %s", subcommand->string);
  if (strcmp(subcommand->string, "encode") == 0)
  {
    rc = builtin_string_encode(bb);
  }
  else if (strcmp(subcommand->string, "decode") == 0)
  {
    rc = builtin_string_decode(bb);
  }
  else if (strcmp(subcommand->string, "=") == 0)
  {
    rc = builtin_string_equal(bb);
  }
  else
  {
    mcsh_raise(bb->status, NULL, 0,
               "mcsh.exception.invalid_subcommand",
               "string: invalid subcommand: '%s'",
               subcommand->string);
    return true;
  }
  return rc;
}

static bool
builtin_string_encode(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  EXCEPTION_SUBARGC_EQ("encode", 2);

  mcsh_value* value = bb->args->data[2];
  const int length = 1024;
  char s[length];
  mcsh_to_string(logger, s, length, value);
  mcsh_value* result = mcsh_value_new_int(s[0]);
  maybe_assign(bb->output, result);

  return true;
}

static bool
builtin_string_decode(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "builtin decode ...");
  EXCEPTION_SUBARGC_EQ("decode", 2);

  mcsh_value* value = bb->args->data[2];
  EXCEPTION_SUBARG_TYPE("decode", value, MCSH_VALUE_INT, 2);
  RAISE_IF(value->integer >= 256 || value->integer < 0,
           bb->status,
           NULL, 0,
           "mcsh.exception.invalid_arguments",
           "string decode: "
           "argument N must be 0 < N < 256: given: N=%i",
           value->integer);

  char t[2];
  t[0] = (char) value->integer;
  t[1] = '\0';
  mcsh_value* result = mcsh_value_new_string(t);
  maybe_assign(bb->output, result);

  return true;
}

static bool
builtin_string_equal(mcsh_bb* bb)
{
  EXCEPTION_ARGC_GE(3);

  bool equal = true;
  mcsh_value* first = bb->args->data[2];
  EXCEPTION_SUBARG_TYPE("=", first, MCSH_VALUE_STRING, 2);
  for (int i = 3; i < (int) bb->args->size; i++)
  {
    mcsh_value* value = bb->args->data[i];
    EXCEPTION_SUBARG_TYPE("=", value, MCSH_VALUE_STRING, i);
    if (strcmp(first->string, value->string) != 0)
    {
      equal = false;
      break;
    }
  }

  mcsh_value* result = mcsh_value_new_int(equal ? 1 : 0);
  maybe_assign(bb->output, result);

  return true;
}

static bool builtin_plus_string(mcsh_bb* bb);
static bool builtin_plus_list  (mcsh_bb* bb);
static bool builtin_plus_table (mcsh_bb* bb);

/** - NAME: drop the variable NAME, as drop does.
    - LIST INDEX... and - TABLE KEY...: delete items from a list (by
    index, from 0) or a table (by key).)  Each index refers to the list as
    it is at that step, so delete the higher index first to delete several
    items.  Raises an exception for an index out of range or a missing key. */
static bool
builtin_minus(mcsh_bb* bb)
{
  mcsh_vm* vm = bb->module->vm;
  mcsh_logger* logger = &vm->logger;
  if (bb->args->size < 2)
    RAISE(bb->status, NULL, 0, "mcsh.minus",
          "- requires a list or table");
  mcsh_value* target = bb->args->data[1];
  mcsh_resolve(target);

  // - NAME is an alias for drop NAME
  if (target->type == MCSH_VALUE_STRING)
  {
    if (bb->args->size != 2)
      RAISE(bb->status, NULL, 0, "mcsh.minus",
            "- NAME takes one name; use - LIST INDEX or - TABLE KEY");
    return mcsh_drop_variable(bb->module, target->string, bb->status);
  }

  for (size_t i = 2; i < bb->args->size; i++)
  {
    mcsh_value* arg = bb->args->data[i];
    mcsh_resolve(arg);
    if (target->type == MCSH_VALUE_LIST)
    {
      int64_t index;
      if (! mcsh_value_integer(arg, &index))
        RAISE(bb->status, NULL, 0, "mcsh.minus",
              "- list index must be an int");
      list_array* L = target->list;
      if (index < 0 || (size_t) index >= L->size)
        RAISE(bb->status, NULL, 0, "mcsh.minus",
              "- list index out of range: %"PRId64, index);
      mcsh_value* item = L->data[index];
      for (size_t j = index + 1; j < L->size; j++)
        L->data[j-1] = L->data[j];
      L->size--;
      if (item->refs > 0)
        mcsh_value_drop(logger, item);
    }
    else if (target->type == MCSH_VALUE_TABLE)
    {
      buffer B;
      buffer_init(&B, 64);
      mcsh_value_buffer(logger, arg, &B);
      void* data = NULL;
      bool found = table_remove(target->table, B.data, &data);
      buffer_finalize(&B);
      if (! found)
        RAISE(bb->status, NULL, 0, "mcsh.minus",
              "- no such key in table");
      mcsh_value* item = data;
      if (item->refs > 0)
        mcsh_value_drop(logger, item);
    }
    else
    {
      char kind[64];
      mcsh_value_type_name(target->type, kind);
      RAISE(bb->status, NULL, 0, "mcsh.minus",
            "- needs a list or table, given a %s", kind);
    }
  }
  maybe_assign(bb->output, target);
  bb->status->code = MCSH_OK;
  return true;
}

static bool
builtin_plus(mcsh_bb* bb)
{
  // printf("builtin_plus: (%zi)\n", bb->args->size);
  mcsh_value* target = bb->args->data[1];
  mcsh_value_type type = target->type;
  bool rc;
  switch (type)
  {
    case MCSH_VALUE_STRING:
      rc = builtin_plus_string(bb);
      break;
    case MCSH_VALUE_LIST:
      rc = builtin_plus_list(bb);
      break;
    case MCSH_VALUE_TABLE:
      rc = builtin_plus_table(bb);
      break;
    default:
      fail("builtin_plus: bad type!");
  }

  // Assume subroutine assigned to bb->result
  return rc;
}

static bool
builtin_plus_string(mcsh_bb* bb)
{
  buffer B;
  buffer_init(&B, bb->args->size * 4);
  char t[1024];
  for (size_t i = 1; i < bb->args->size; i++)
  {
    mcsh_value* value = bb->args->data[i];
    mcsh_resolve(value);
    mcsh_to_string(&bb->module->vm->logger, t, 1024, value);
    buffer_cat(&B, t);
  }
  mcsh_value* result = mcsh_value_new_string_null();
  result->string = B.data;
  maybe_assign(bb->output, result);
  return true;
}

static bool
builtin_plus_list(mcsh_bb* bb)
{
  mcsh_value* target = bb->args->data[1];
  list_array* L = target->list;
  for (size_t i = 2; i < bb->args->size; i++)
  {
    mcsh_value_grab(&bb->module->vm->logger, bb->args->data[i]);
    list_array_add(L, bb->args->data[i]);
  }
  maybe_assign(bb->output, target);
  // printf("new list size: %zi\n", L->size);
  return true;
}

static bool
builtin_plus_table(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(3);
  mcsh_value* target = bb->args->data[1];
  mcsh_value* key    = bb->args->data[2];
  mcsh_value* value  = bb->args->data[3];
  mcsh_table_add(&bb->module->vm->logger,
                 target, key, value);
  maybe_assign(bb->output, target);
  // printf("new table size: %i\n", target->table->size);
  return true;
}

static bool
builtin_incr(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "builtin incr ...");

  mcsh_value* target = bb->args->data[1];
  valgrind_assert(target->type == MCSH_VALUE_STRING);
  char* name = target->string;
  mcsh_value* v;
  mcsh_stack_search(logger, bb->module->vm->stack.current, name, &v);

  int64_t i;
  bool rc = mcsh_value_integer(v, &i);
  CHECK(rc, "builtin_incr: not integer");
  i++;
  mcsh_value* new = mcsh_value_new_int(i);
  mcsh_set_value(bb->module, name, new, bb->status);
  // TODO: check status
  maybe_assign(bb->output, &mcsh_null);
  return true;
}

static bool builtin_format_args(mcsh_bb* bb, buffer* out);

/** exit [CODE [FORMAT ARGS...]]: with a format, print the formatted
    message to standard error first, then exit with CODE */
static bool
builtin_exit(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  int64_t code = EXIT_SUCCESS;
  if (bb->args->size > 1)
  {
    mcsh_value* value = bb->args->data[1];
    mcsh_resolve(value);
    bool rc = mcsh_value_integer(value, &code);
    CHECK(rc, "builtin_exit: not integer");
    LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
        "builtin exit: code=%"PRId64, code);
  }
  if (bb->args->size > 2)
  {
    // The format and its arguments are the words after the code: format
    // them as printf does, with the code removed from the list
    list_array A;
    list_array_init(&A, bb->args->size - 1);
    list_array_add(&A, bb->args->data[0]);
    for (size_t i = 2; i < bb->args->size; i++)
      list_array_add(&A, bb->args->data[i]);
    mcsh_bb fmt_bb = *bb;
    fmt_bb.args = &A;
    buffer B;
    buffer_init(&B, 64);
    builtin_format_args(&fmt_bb, &B);
    if (bb->status->code == MCSH_OK)
      fprintf(stderr, "%s\n", B.data);
    buffer_finalize(&B);
    list_array_finalize(&A);
    PROPAGATE(bb->status);
  }
  *bb->output = &mcsh_null;
  bb->status->code  = MCSH_EXIT;
  bb->status->value = mcsh_value_new_int(code);
  return true;
}

static bool
builtin_expr(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  buffer B;
  buffer_init(&B, bb->args->size * 4);
  LOG(MCSH_LOG_BUILTIN, MCSH_DEBUG,
           "builtin: expr: (%zi)", bb->args->size);
  for (size_t i = 1; i < bb->args->size; i++)
  {
    mcsh_value* value = bb->args->data[i];
    mcsh_resolve(value);
    const int length = 64;
    char t[length];
    mcsh_to_string(logger, t, length, value);
    // Re-quote values that came from a source-level quoted string
    // literal so the second (calc) parse pass below sees them as quoted
    // string literals again -- otherwise quoted-ness (and the type
    // checking it enables in eval_binary()) would be lost on this
    // stringify/reparse round trip. Checking value->quoted rather than
    // value->type == MCSH_VALUE_STRING matters: operator words like "+"
    // are ALSO MCSH_VALUE_STRING but must NOT be quoted here, or the
    // second-pass lexer would misread them as string literals instead of
    // operators.
    if (value->quoted)
      buffer_catc(&B, '"');
    buffer_cat (&B, t);
    if (value->quoted)
      buffer_catc(&B, '"');
    buffer_catc(&B, ' ');
  }
  buffer_catc(&B, '\n');
  // printf("builtin_expr string: '%s'\n", B.data);
  buffer_cat(&B, "\n");

  mcsh_value* result;
  mcsh_node* node;
  mcsh_expr_scan(B.data, &node, bb->status);
  // printf("scan ok.\n");
  PROPAGATE(bb->status);

  mcsh_expr* expr;
  mcsh_node_to_expr(node, &expr);
  // printf("translate OK\n");

  // mcsh_expr_print(expr, 0);

  bool rc = mcsh_expr_eval(bb->module->vm, expr, &result, bb->status);
  // printf("execute\n");
  CHECK(rc, "mcsh: expr execution failed!\n");
  PROPAGATE(bb->status);

  maybe_assign(bb->output, result);
  return true;
}

static bool
builtin_set(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(2);
  mcsh_logger* logger = &bb->module->vm->logger;
  mcsh_value* target = bb->args->data[1];
  buffer b;
  buffer_init(&b, 16);
  // mcsh_value_buffer
  valgrind_assert_msg(target->type == MCSH_VALUE_STRING,
                      "type: %i", target->type);
  char* name = target->string;
  mcsh_value* value = bb->args->data[2];
  // mcsh_value_debug(value);
  // printf("set type: %i\n", value->type);
  // mcsh_value* clone = mcsh_value_clone(value);
  /* mcsh_log(&bb->module->vm->logger, MCSH_LOG_DATA, MCSH_LOG_INFO, */
  /*          "clone: %p"); */
  bool rc = mcsh_set_value(bb->module, name, value, bb->status);
  // Need to grab when doing: = x $T[$k]
  mcsh_value_grab(logger, value);
  // printf("value: %p\n", value);
  maybe_assign(bb->output, value);
  // printf("out type: %i\n", (*(bb->output))->type);
  return rc;
}

/** Set variable name to value unless it is already defined: as a
    variable, a module or global variable, an environment variable,
    or a special such as $this.  This is the same test as $+name. */
static bool
set_if_undefined(mcsh_bb* bb, mcsh_value* target, mcsh_value* value)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  RAISE_IF(target->type != MCSH_VALUE_STRING,
           bb->status, NULL, 0, "mcsh.invalid_arguments",
           "default: the variable name must be a string");
  char* name = target->string;

  mcsh_value* existing;
  if (mcsh_stack_search(logger, bb->module->vm->stack.current,
                        name, &existing))
    return true;  // already defined: do nothing

  bool rc = mcsh_set_value(bb->module, name, value, bb->status);
  // Need to grab when doing: := x $T[$k]
  mcsh_value_grab(logger, value);
  maybe_assign(bb->output, value);
  return rc;
}

static bool
builtin_set_if_undefined(mcsh_bb* bb)
/** := name value   or   := name=value ...
    default is a synonym for :=.  Sets each variable only if it is
    not already defined (see set_if_undefined()). */
{
  maybe_assign(bb->output, &mcsh_null);
  list_array* args = bb->args;

  // name=value pairs arrive (via pair_to_stmt) as a "=" marker
  // followed by the name and the value: three arguments each.
  mcsh_value* first = args->size > 1 ? args->data[1] : NULL;
  bool pairs = first != NULL && first->type == MCSH_VALUE_STRING &&
               strcmp(first->string, "=") == 0;
  if (! pairs)
  {
    EXCEPTION_ARGC_EQ(2);
    return set_if_undefined(bb, args->data[1], args->data[2]);
  }

  mcsh_value* command = args->data[0];
  RAISE_IF((args->size - 1) % 3 != 0, bb->status, NULL, 0,
           "mcsh.invalid_arguments",
           "%s: give NAME VALUE, or one or more NAME=VALUE",
           command->string);
  for (size_t i = 1; i < args->size; i += 3)
  {
    mcsh_value* marker = args->data[i];
    RAISE_IF(marker->type != MCSH_VALUE_STRING ||
             strcmp(marker->string, "=") != 0,
             bb->status, NULL, 0, "mcsh.invalid_arguments",
             "%s: give NAME VALUE, or one or more NAME=VALUE",
             command->string);
    set_if_undefined(bb, args->data[i+1], args->data[i+2]);
    PROPAGATE(bb->status);
  }
  return true;
}

static bool
builtin_drop(mcsh_bb* bb)
{
  mcsh_value* target = bb->args->data[1];
  buffer b;
  buffer_init(&b, 16);
  // mcsh_value_buffer
  valgrind_assert_msg(target->type == MCSH_VALUE_STRING,
                      "type: %i", target->type);
  char* name = target->string;
  bool rc = mcsh_drop_variable(bb->module, name, bb->status);
  return rc;
}

static void link_to_global(mcsh_module* module,
                           const char* name, mcsh_value* global);

static bool
builtin_global(mcsh_bb* bb)
{
  printf("builtin_global: (%zi)\n", bb->args->size);
  mcsh_value* target = bb->args->data[1];
  mcsh_resolve(target);
  valgrind_assert(target->type == MCSH_VALUE_STRING);
  char* name = target->string;
  mcsh_module* module = bb->module;
  mcsh_value* global;
  if (table_search(&module->vm->globals, name, (void*) &global))
  {
    printf("link to existing global: '%s'\n", name);
  }
  else
  {
    global = mcsh_value_new_null();
    printf("new global: '%s'\n", name);
    table_add(&module->vm->globals, name, global);
  }
  link_to_global(module, name, global);
  maybe_assign(bb->output, global);
  return true;
}

static void
link_to_global(mcsh_module* module,
               const char* name, mcsh_value* global)
{

  mcsh_value* value = mcsh_value_new_link(global);
  strmap_add(&module->vm->stack.current->vars, name, value);
}

static void link_to_public(mcsh_module* module,
                           const char* name, mcsh_value* public);

static bool
builtin_public(mcsh_bb* bb)
{
  mcsh_log(&bb->module->vm->logger, MCSH_LOG_BUILTIN, MCSH_DEBUG,
           "builtin_public: (%zi)", bb->args->size);
  mcsh_value* target = bb->args->data[1];
  mcsh_resolve(target);
  valgrind_assert(target->type == MCSH_VALUE_STRING);
  char* name = target->string;
  mcsh_module* module = bb->module;
  mcsh_value* public;
  if (strmap_search(&module->vars, name, (void*) &public))
  {
    printf("link to existing public: '%s'\n", name);
  }
  else
  {
    public = mcsh_value_new_null();
    mcsh_log(&bb->module->vm->logger, MCSH_LOG_BUILTIN, MCSH_DEBUG,
             "new public: '%s'\n", name);
    strmap_add(&module->vars, name, public);
  }
  link_to_public(module, name, public);
  maybe_assign(bb->output, public);
  return true;
}

static void
link_to_public(mcsh_module* module,
               const char* name, mcsh_value* public)
{
  mcsh_value* value = malloc(sizeof(mcsh_value));
  value->type = MCSH_VALUE_LINK;
  value->link = public;
  strmap_add(&module->vm->stack.current->vars, name, value);
}

void mcsh_strings_to_args(mcsh_vm* vm, char** A, list_array* L);

/** One parameter a builtin takes, written as in a script signature:
    "-NAME:type" (a flag), "NAME:type" (positional), "..." (extras).
    dflt is the default's text, or NULL for none.  A bare "-NAME" is a
    bool flag, as in a signature. */
typedef struct
{
  const char* spec;
  const char* dflt;
} bparam;

/** The parsed arguments of a builtin, bound by the same signature
    code that a script's signature uses. */
typedef struct
{
  mcsh_signature  sg;
  mcsh_parameters P;
} bargs;

/** Parse bb->args[1..] against params.  The params are turned into a
    signature by mcsh_signature_parse_values(), and the words are bound
    by mcsh_parameterize(), so types, defaults and flags are checked the
    same way as for a script.  Sets bb->status on error. */
static bool
bargs_parse(bargs* a, mcsh_bb* bb, const bparam* params, size_t n)
{
  mcsh_module* module = bb->module;

  // Declaration words: "spec", or "=", "spec", "default" for a default
  list_array D;
  list_array_init(&D, 3 * n + 1);
  for (size_t i = 0; i < n; i++)
  {
    if (params[i].dflt != NULL)
    {
      list_array_add(&D, mcsh_value_new_string("="));
      list_array_add(&D, mcsh_value_new_string(params[i].spec));
      list_array_add(&D, mcsh_value_new_string(params[i].dflt));
    }
    else
      list_array_add(&D, mcsh_value_new_string(params[i].spec));
  }
  mcsh_signature_parse_values(module, &a->sg, &D, bb->status);
  list_array_finalize(&D);
  if (bb->status->code != MCSH_OK)
    return false;

  // The words of the builtin, as arguments (names NULL: positional)
  size_t N = list_array_size(bb->args);
  list_array A;
  list_array_init(&A, N);
  for (size_t i = 1; i < N; i++)
  {
    mcsh_arg* arg = malloc_checked(sizeof(mcsh_arg));
    arg->name  = NULL;
    arg->value = bb->args->data[i];
    mcsh_resolve(arg->value);
    arg->text  = false;
    list_array_add(&A, arg);
  }
  mcsh_parameterize(&a->sg, &A, &a->P, bb->status);
  for (size_t i = 0; i < list_array_size(&A); i++)
    free(list_array_get(&A, i));
  list_array_finalize(&A);
  return bb->status->code == MCSH_OK;
}

/** The slot index of a named parameter, or -1 */
static int
bargs_slot(bargs* a, const char* name)
{
  for (uint16_t k = 0; k < a->sg.count; k++)
    if (strcmp(a->sg.slots[k].name, name) == 0)
      return k;
  return -1;
}

/** The bound value of a named parameter, or NULL if it has none */
static mcsh_value*
bargs_value(bargs* a, const char* name)
{
  int k = bargs_slot(a, name);
  return k >= 0 ? a->P.values[k] : NULL;
}

/** Was the bool flag given? */
static bool
bargs_flag(bargs* a, const char* name)
{
  mcsh_value* v = bargs_value(a, name);
  return v != NULL && v->integer != 0;
}

/** The doc of the word that a bound value came from, or NULL.  Values
    passed through unchanged keep their identity, so the word is found
    by pointer. */
static char*
bargs_doc(mcsh_bb* bb, mcsh_value* value)
{
  if (bb->docs == NULL)
    return NULL;
  for (size_t i = 1; i < list_array_size(bb->args); i++)
    if (bb->args->data[i] == value)
      return bb->docs[i];
  return NULL;
}

static void
bargs_free(bargs* a)
{
  mcsh_parameters_finalize(&a->P);
}

/** Give each signature slot the documentation of its word, if any.
    words are the extras of the signature, in order: each is a word of
    the script's declaration, so its doc is found by bargs_doc(). */
static void
sg_assign_docs(mcsh_bb* bb, list_array* words, mcsh_signature* sg,
               mcsh_logger* logger)
{
  size_t n = list_array_size(words);
  size_t slot = 0;
  for (size_t i = 0; i < n && slot < sg->count; )
  {
    char b[1024];
    mcsh_value* w = words->data[i];
    mcsh_to_string(logger, b, 1024, w);
    // A default "name=value" is three words: "=", name, value
    char* doc;
    if (strcmp(b, "=") == 0 && i + 2 < n)
    {
      doc = bargs_doc(bb, words->data[i+2]);
      if (doc == NULL)
        doc = bargs_doc(bb, words->data[i+1]);
      i += 3;
    }
    else
    {
      doc = bargs_doc(bb, w);
      i += 1;
    }
    if (doc != NULL)
      sg->slots[slot].doc = strdup_checked(doc);
    slot++;
  }
}

/** The label shown in the help for a slot: NAME, -NAME or -NAME VALUE */
static void
sg_label(mcsh_slot* slot, char* out, size_t size)
{
  if (!slot->flag)
    snprintf(out, size, "%s", slot->name);
  else if (slot->type == MCSH_VALUE_BOOL)
    snprintf(out, size, "-%s", slot->name);
  else
    snprintf(out, size, "-%s VALUE", slot->name);
}

/** One help line: the label, then its description.  A description
    may span lines; the continuation lines line up under it.  A line
    with no description has no trailing spaces. */
static void
sg_row(size_t width, const char* label, const char* doc)
{
  if (doc == NULL || doc[0] == '\0')
  {
    printf("  %s\n", label);
    return;
  }
  printf("  %-*s  ", (int) width, label);
  for (const char* p = doc; *p != '\0'; p++)
  {
    if (*p == '\n')
      printf("\n%*s", (int) width + 4, "");
    else
      putchar(*p);
  }
  printf("\n");
}

/** One help row for a parameter: its doc, then its type if it has one,
    then its default value if it has one, e.g. "count (type: int)
    (default: 5)" */
static void
sg_slot_row(mcsh_vm* vm, size_t width, const char* label,
            mcsh_slot* slot)
{
  char type[128] = "";
  if (slot->type != MCSH_VALUE_ANY)
  {
    char name[64];
    mcsh_value_type_name(slot->type, name);
    snprintf(type, sizeof(type), "(type: %s)", name);
  }
  char def[512] = "";
  if (slot->dflt != NULL)
  {
    char v[256];
    mcsh_to_string(&vm->logger, v, sizeof(v), slot->dflt);
    if (slot->dflt->type == MCSH_VALUE_STRING && v[0] == '\0')
      snprintf(def, sizeof(def), "(default: \"\")");
    else
      snprintf(def, sizeof(def), "(default: %s)", v);
  }
  size_t n = 4 + (slot->doc != NULL ? strlen(slot->doc) : 0) +
             strlen(type) + strlen(def);
  char* text = malloc_checked(n);
  text[0] = '\0';
  if (slot->doc != NULL)
    strcat(text, slot->doc);
  if (type[0] != '\0')
  {
    if (text[0] != '\0')
      strcat(text, " ");
    strcat(text, type);
  }
  if (def[0] != '\0')
  {
    if (text[0] != '\0')
      strcat(text, " ");
    strcat(text, def);
  }
  sg_row(width, label, text[0] != '\0' ? text : NULL);
  free(text);
}

/** The usage line for a name and signature, e.g. "usage: f [P]".
    With help set, -h is listed too. */
static void
sg_print_usage(const char* name, mcsh_signature* sg, bool help)
{
  printf("usage: %s", name);
  if (help)
    printf(" [-h]");
  for (uint16_t i = 0; i < sg->count; i++)
  {
    mcsh_slot* slot = &sg->slots[i];
    char label[256];
    sg_label(slot, label, sizeof(label));
    if (slot->flag)
      printf(" [%s]", label);
    else if (slot->dflt != NULL)
      printf(" [%s]", label);
    else
      printf(" %s", label);
  }
  if (sg->rest != NULL)
    printf(" [%s ...]", sg->rest);
  else if (sg->extras)
    printf(" [...]");
  printf("\n");
}

/** Print the python-style help screen for a script's signature */
static void
sg_print_help(mcsh_vm* vm, mcsh_signature* sg)
{
  const char* script = vm->argv[0];
  const char* base = strrchr(script, '/');
  base = base != NULL ? base + 1 : script;

  sg_print_usage(base, sg, true);
  if (sg->description != NULL)
    printf("\n%s\n", sg->description);

  // Column for the descriptions: wide enough for every label, and
  // at least as wide as "-h"
  size_t width = 2;
  for (uint16_t i = 0; i < sg->count; i++)
  {
    char label[256];
    sg_label(&sg->slots[i], label, sizeof(label));
    if (strlen(label) > width)
      width = strlen(label);
  }

  bool any_positional = false;
  for (uint16_t i = 0; i < sg->count; i++)
    if (!sg->slots[i].flag)
      any_positional = true;
  if (any_positional)
  {
    printf("\npositional arguments:\n");
    for (uint16_t i = 0; i < sg->count; i++)
    {
      mcsh_slot* slot = &sg->slots[i];
      if (slot->flag)
        continue;
      sg_slot_row(vm, width, slot->name, slot);
    }
  }

  printf("\noptions:\n");
  sg_row(width, "-h", "show this help message and exit");
  for (uint16_t i = 0; i < sg->count; i++)
  {
    mcsh_slot* slot = &sg->slots[i];
    if (!slot->flag)
      continue;
    char label[256];
    sg_label(slot, label, sizeof(label));
    sg_slot_row(vm, width, label, slot);
  }
}

static bool
builtin_signature(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_signature: (%zi) argc=%u",
      bb->args->size, bb->module->vm->argc);
  mcsh_module* module = bb->module;
  mcsh_vm*     vm     = module->vm;

  // -H "text" gives the script a description; the rest is the signature
  // of the script.  Parsed by the same binder as a script's own signature.
  static const bparam sg_params[] = {
    { "-H:string", "" },
    { "...",       NULL },
  };
  bargs ba;
  bargs_parse(&ba, bb, sg_params, 2);
  PROPAGATE(bb->status);

  char* description = NULL;
  mcsh_value* H = bargs_value(&ba, "H");
  if (H != NULL && H->string[0] != '\0')
    description = strdup_checked(H->string);

  mcsh_signature sg;
  mcsh_signature_parse_values(module, &sg, &ba.P.extra_values, bb->status);
  PROPAGATE(bb->status);
  sg.description = description;
  sg_assign_docs(bb, &ba.P.extra_values, &sg, &module->vm->logger);

  // -h prints the help for this script and exits
  for (unsigned int i = 1; i < vm->argc; i++)
  {
    if (strcmp(vm->argv[i], "-h") == 0)
    {
      sg_print_help(vm, &sg);
      *bb->output = &mcsh_null;
      bb->status->code  = MCSH_EXIT;
      bb->status->value = mcsh_value_new_int(EXIT_SUCCESS);
      return true;
    }
  }

  /** List of mcsh_arg*.  vm->argv[0] is the script name; the script
      args that feed the signature start at vm->argv[1]. */
  list_array A;
  mcsh_strings_to_args(vm, vm->argv + 1, &A);

  mcsh_parameters P;
  mcsh_parameterize(&sg, &A, &P, bb->status);
  PROPAGATE(bb->status);

  for (size_t i = 0; i < P.count; i++)
  {
    char* name = P.names[i]; // bb->args->data[i];
    LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "signature: name '%s'", name);
    mcsh_value* global = P.values[i];
      // mcsh_value_new(vm->argv[i]);
    mcsh_value* old;
    if (table_set(&module->vm->globals, name, global,
                  (void*) &old))
    {} // TODO: clean up old value
    else
    {
      LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
          "signature: set new global: '%s'", name);
    }
    link_to_global(module, name, global);
  }

  // A named rest parameter becomes a global list of the leftovers
  if (sg.rest != NULL)
  {
    mcsh_value* rest = mcsh_rest_list(vm, &P);
    mcsh_value* old;
    table_set(&module->vm->globals, sg.rest, rest, (void*) &old);
    // The globals table holds a reference (see mcsh_set_value())
    mcsh_value_grab(logger, rest);
    link_to_global(module, sg.rest, rest);
  }

  // From now on $1, $@ and $* see only the positional arguments, not
  // the flags that signature consumed.  Any earlier shift is reset.
  mcsh_entry* me = mcsh_entry_module(vm->stack.current);
  if (me != NULL)
  {
    const char* script =
      (vm->argv != NULL && vm->argv[0] != NULL) ? vm->argv[0] : "";
    list_array* MA = list_array_construct(P.positional.size + 1);
    list_array_add(MA, mcsh_value_new_string(script));
    for (size_t k = 0; k < P.positional.size; k++)
      list_array_add(MA, P.positional.data[k]);
    // Frees the old list only; the module owns it
    if (me->args != NULL) list_array_free(me->args);
    me->args  = MA;
    me->shift = 0;
  }

  maybe_assign(bb->output, &mcsh_null);
  bargs_free(&ba);
  list_array_finalize(&A);
  return true;
}

static bool
builtin_shift(mcsh_bb* bb)
/** shift [N]: drop the first N positional arguments (default 1), so
    that $1 is the next one.  Returns true, or false if fewer than N
    were left; then it drops all of them.  Only the shift counter of
    the owning frame or module changes, not argc or argv. */
{
  RAISE_IF(bb->args->size > 2, bb->status, NULL, 0,
           "mcsh.invalid_arguments",
           "shift: takes at most 1 argument, given %zi",
           bb->args->size - 1);
  int64_t n = 1;
  if (bb->args->size == 2)
  {
    mcsh_value* v = bb->args->data[1];
    mcsh_resolve(v);
    RAISE_IF(!mcsh_value_integer(v, &n) || n < 0,
             bb->status, NULL, 0, "mcsh.invalid_arguments",
             "shift: N must be a non-negative integer");
  }

  mcsh_entry* owner;
  list_array* A = mcsh_args(bb->module->vm->stack.current, &owner);
  int64_t left = 0;
  if (A != NULL)
    left = (int64_t) A->size - 1 - owner->shift;
  if (left < 0) left = 0;

  bool ok = (n <= left);
  if (A != NULL)
    owner->shift += (int) (ok ? n : left);
  maybe_assign(bb->output, mcsh_value_new_bool(ok));
  return true;
}

static inline mcsh_fn_type fn_string2type(mcsh_logger* logger,
                                          const char* name);

static bool
builtin_doc(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  mcsh_value* name = bb->args->data[1];
  mcsh_resolve(name);
  RAISE_IF(name->type != MCSH_VALUE_STRING, bb->status, NULL, 0,
           "mcsh.invalid_arguments", "?: name must be a string");
  mcsh_value* f = NULL;
  RAISE_IF(!mcsh_stack_search(logger, bb->module->vm->stack.current,
                              name->string, &f),
           bb->status, NULL, 0, "mcsh.invalid_arguments",
           "?: no such function: '%s'", name->string);
  RAISE_IF(f->type != MCSH_VALUE_FUNCTION, bb->status, NULL, 0,
           "mcsh.invalid_arguments",
           "?: not a function: '%s'", name->string);
  // The usage line shows the parameters, then the doc if there is one
  mcsh_signature* sg = &f->function->signature;
  sg_print_usage(name->string, sg, false);
  if (f->function->doc != NULL)
    printf("%s\n", f->function->doc);

  // Then each parameter with its doc, type and default, as in -h
  size_t width = 2;
  for (uint16_t i = 0; i < sg->count; i++)
  {
    char label[256];
    sg_label(&sg->slots[i], label, sizeof(label));
    if (strlen(label) > width)
      width = strlen(label);
  }
  for (uint16_t i = 0; i < sg->count; i++)
  {
    char label[256];
    sg_label(&sg->slots[i], label, sizeof(label));
    sg_slot_row(bb->module->vm, width, label, &sg->slots[i]);
  }
  *bb->output = &mcsh_null;
  return true;
}

static bool
builtin_function(mcsh_bb* bb)
{
  mcsh_value* v0 = bb->args->data[0];
  valgrind_assert(v0->type == MCSH_VALUE_STRING);
  char* this = v0->string;

  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin_%s: (%zi)", this, bb->args->size);
  mcsh_fn_type type = fn_string2type(logger, this);

  valgrind_assert_msg(bb->args->size == 4, "simple function plz!");

  mcsh_value* name = bb->args->data[1];
  valgrind_assert_msg(name->type == MCSH_VALUE_STRING,
                      "function name must be a string!");
  // sgtokens: signature list as unprocessed text tokens
  mcsh_value* sgtokens = bb->args->data[2];
  valgrind_assert_msg(sgtokens->type == MCSH_VALUE_BLOCK,
                      "function signature must be a block!");
  mcsh_value* body = bb->args->data[3];
  valgrind_assert_msg(body->type == MCSH_VALUE_BLOCK,
                      "function body must be a block!");

  mcsh_value* f = mcsh_value_new_function(bb->module,
                                          type,
                                          name->string,
                                          sgtokens->block,
                                          body->block,
                                          bb->status);
  // The name's documentation, name@{doc}, is the function's doc
  if (bb->docs != NULL && bb->docs[1] != NULL)
    f->function->doc = strdup_checked(bb->docs[1]);
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "CONSTRUCTED %s: %p %p %i",
      this, f, f->function, f->function->type);
  if (mcsh_log_check(logger, MCSH_LOG_BUILTIN, MCSH_INFO))
    mcsh_signature_print(&f->function->signature);
  mcsh_set_value(bb->module, name->string, f, bb->status);
  // TODO: check status

  // A definition has no value; the interactive loop needs one
  maybe_assign(bb->output, &mcsh_null);
  return true;
}

static inline mcsh_fn_type
fn_string2type(mcsh_logger* logger, const char* name)
{
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "name: '%s'", name);
  lookup_entry L[4] =
    {{MCSH_FN_NORMAL,  "function"},
     {MCSH_FN_INPLACE, "inplace"},
     {MCSH_FN_MACRO,   "macro"},
     lookup_sentinel
    };
  int t = lookup_by_text(L, name);
  valgrind_assert(t >= 0);
  mcsh_fn_type result = t;
  return result;
}

static bool builtin_os_env(mcsh_bb* bb);
static bool builtin_os_pwd(mcsh_bb* bb);
static bool builtin_os_cd (mcsh_bb* bb);
static bool builtin_os_pid(mcsh_bb* bb);
static bool builtin_os_dirname(mcsh_bb* bb);
static bool builtin_os_basename(mcsh_bb* bb);
static bool builtin_os_resolve(mcsh_bb* bb);
static bool builtin_os_rename(mcsh_bb* bb);
static bool builtin_os_remove(mcsh_bb* bb);
static bool builtin_os_mkdir(mcsh_bb* bb);
static bool builtin_os_stat(mcsh_bb* bb);

static bool
builtin_os(mcsh_bb* bb)
{
  if (bb->args->size <= 1)
    RAISE(bb->status, NULL, 0, "mcsh.exception.invalid_arguments",
          "builtin os: requires a subcommand");
  PROPAGATE(bb->status);

  mcsh_value* subcommand = bb->args->data[1];
  mcsh_resolve(subcommand);
  RAISE_IF(subcommand->type != MCSH_VALUE_STRING, bb->status, NULL, 0,
           "mcsh.exception.invalid_arguments",
           "builtin os: subcommand must be a word");
  PROPAGATE(bb->status);

  bool rc;
  if (strcmp(subcommand->string, "env") == 0)
    rc = builtin_os_env(bb);
  else if (strcmp(subcommand->string, "pwd") == 0)
    rc = builtin_os_pwd(bb);
  else if (strcmp(subcommand->string, "pid") == 0)
    rc = builtin_os_pid(bb);
  else if (strcmp(subcommand->string, "..") == 0)
    rc = builtin_os_dirname(bb);
  else if (strcmp(subcommand->string, "file") == 0)
    rc = builtin_os_basename(bb);
  else if (strcmp(subcommand->string, "resolve") == 0)
    rc = builtin_os_resolve(bb);
  else if (strcmp(subcommand->string, "mv") == 0)
      rc = builtin_os_rename(bb);
  else if (strcmp(subcommand->string, "rm") == 0)
      rc = builtin_os_remove(bb);
  else if (strcmp(subcommand->string, "mkdir") == 0)
      rc = builtin_os_mkdir(bb);
  else if (strcmp(subcommand->string, "stat") == 0)
      rc = builtin_os_stat(bb);

  else
  {
    RAISE(bb->status, NULL, 0, "mcsh.exception.invalid_arguments",
          "builtin os: unknown subcommand: '%s'", subcommand->string);
    return true;
  }

  CHECK(rc, "builtin os failed");

  return true;
}

static bool
builtin_os_env(mcsh_bb* bb)
{
  printf("getcwd: %zi\n", bb->args->size);
  mcsh_value* key = bb->args->data[2];
  mcsh_resolve(key);
  valgrind_assert(key->type == MCSH_VALUE_STRING);
  char* s = getenv(key->string);
  valgrind_assert(s != NULL);
  mcsh_value* result = mcsh_value_new_string(s);
  maybe_assign(bb->output, result);
  return true;
}

static bool
builtin_os_pwd(mcsh_bb* bb)
{
  // valgrind_assert(args->size == 1);
  char p[PATH_MAX];
  char* t = getcwd(p, PATH_MAX);
  if (t == NULL)
  {
    printf("error in getcwd\n");
    perror("mcsh:");
    return false;
  }
  printf("%s\n", p);
  mcsh_value* result = mcsh_value_new_string(p);
  *bb->output = result;
  return true;
}

/** cd DIR: change the working directory (raises on failure) */
static bool
builtin_cd(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(1);
  mcsh_value* path = bb->args->data[1];
  mcsh_resolve(path);
  TYPE_CHECK(path, MCSH_VALUE_STRING, bb->status, "cd", 1,
             "argument must be a string directory name");
  // Use shell_chdir(), never chdir():
  //     it keeps the environment's PWD right.
  bool ok = shell_chdir(path->string);
  RAISE_IF(!ok, bb->status, NULL, 0, "mcsh.os",
           "could not cd to: '%s' : %s",
           path->string, strerror(errno));
  *bb->output = &mcsh_null;
  return true;
}

static bool
builtin_os_pid(mcsh_bb* bb)
{
  valgrind_assert(bb->args->size == 2);
  pid_t pid = getpid();
  *bb->output = mcsh_value_new_int(pid);
  return true;
}

static bool
builtin_os_dirname(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(2);
  mcsh_value* a = bb->args->data[2];
  char t[PATH_MAX];
  strcpy(t, a->string);
  parent(t);
  *bb->output = mcsh_value_new_string(t);
  return true;
}

static bool
builtin_os_basename(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(2);
  mcsh_value* a = bb->args->data[2];
  char t[PATH_MAX];
  strcpy(t, a->string);
  char* b = basename(t);
  *bb->output = mcsh_value_new_string(b);
  return true;
}

static bool
builtin_os_resolve(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(2);
  mcsh_value* a = bb->args->data[2];
  char t[PATH_MAX];
  strcpy(t, a->string);
  char b[PATH_MAX];
  char* p = realpath(t, b);
  if (p == NULL)
    RAISE(bb->status, NULL, 0, "mcsh.os",
          "could not resolve: '%s' %s", t, strerror(errno));
  *bb->output = mcsh_value_new_string(b);
  return true;
}

static bool
builtin_os_rename(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(3);
  mcsh_value* a = bb->args->data[2];
  mcsh_value* b = bb->args->data[3];
  TYPE_CHECK(a, MCSH_VALUE_STRING, bb->status, "mv", 2,
             "argument must be a string filename");
  TYPE_CHECK(b, MCSH_VALUE_STRING, bb->status, "mv", 3,
             "argument must be a string filename");

  char* a_name = a->string;
  char* b_name = b->string;

  UNUSED mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "mv: '%s' to '%s'\n",
                                        a_name, b_name);
  int rc = rename(a_name, b_name);

  RAISE_IF(rc != 0, bb->status, NULL, 0, "mcsh.os",
           "could not rename: '%s' to '%s' : %s",
           a_name, b_name, strerror(errno));

  *bb->output = mcsh_value_new_int(0);
  return true;
}

static bool
builtin_os_remove(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(2);
  mcsh_value* v = bb->args->data[2];
  TYPE_CHECK(v, MCSH_VALUE_STRING, bb->status, "rm", 2,
             "argument must be a string filename");

  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "rm: '%s'", v->string);

  int rc = unlink(v->string);

  RAISE_IF(rc != 0, bb->status, NULL, 0, "mcsh.os",
           "could not remove: '%s' : %s",
           v->string, strerror(errno));

  *bb->output = mcsh_value_new_int(0);
  return true;
}

/** Create directory path, including any missing parents (mkdir -p).
    An already-existing component is not an error. */
static bool
os_mkdir_p(const char* path)
{
  char t[PATH_MAX];
  size_t n = strlcpyj(t, path, PATH_MAX);
  if (n >= PATH_MAX) return false;
  // Strip a trailing slash so the final component is created below.
  if (n > 0 && t[n-1] == '/') t[n-1] = '\0';
  for (char* p = t + 1; *p != '\0'; p++)
  {
    if (*p != '/') continue;
    *p = '\0';
    if (mkdir(t, 0777) != 0 && errno != EEXIST) return false;
    *p = '/';
  }
  if (mkdir(t, 0777) != 0 && errno != EEXIST) return false;
  return true;
}

static bool
builtin_os_mkdir(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(2);
  mcsh_value* v = bb->args->data[2];
  TYPE_CHECK(v, MCSH_VALUE_STRING, bb->status, "mkdir", 2,
             "argument must be a string directory name");

  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "mkdir: '%s'", v->string);

  bool ok = os_mkdir_p(v->string);
  RAISE_IF(!ok, bb->status, NULL, 0, "mcsh.os",
           "could not mkdir: '%s' : %s", v->string, strerror(errno));

  *bb->output = mcsh_value_new_int(0);
  return true;
}

static inline void table_put_int(mcsh_vm* vm, mcsh_value* table,
                                 const char* key, int64_t value);

static const char* errno_symbol(int e);

/** os stat PATH: a table of the stat(2) fields of PATH: dev, ino,
    mode, nlink, uid, gid, size, blksize, blocks, atime, mtime,
    ctime, and type ("file", "dir", "chr", "blk", "fifo", "sock",
    "other").  If PATH cannot be stat'ed, the table has only
    error, the errno value (e.g. ENOENT). */
static bool
builtin_os_stat(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(2);
  mcsh_value* v = bb->args->data[2];
  TYPE_CHECK(v, MCSH_VALUE_STRING, bb->status, "stat", 2,
             "argument must be a file name");

  mcsh_vm* vm = bb->module->vm;
  mcsh_logger* logger = &vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "os stat: '%s'", v->string);

  mcsh_value* result = mcsh_value_new_table(vm, 16);
  struct stat s;
  if (stat(v->string, &s) != 0)
  {
    mcsh_table_add(logger, result,
                   mcsh_value_new("error"),
                   mcsh_value_new(errno_symbol(errno)));
  }
  else
  {
    table_put_int(vm, result, "dev",     (int64_t) s.st_dev);
    table_put_int(vm, result, "ino",     (int64_t) s.st_ino);
    table_put_int(vm, result, "mode",    (int64_t) s.st_mode);
    table_put_int(vm, result, "nlink",   (int64_t) s.st_nlink);
    table_put_int(vm, result, "uid",     (int64_t) s.st_uid);
    table_put_int(vm, result, "gid",     (int64_t) s.st_gid);
    table_put_int(vm, result, "size",    (int64_t) s.st_size);
    table_put_int(vm, result, "blksize", (int64_t) s.st_blksize);
    table_put_int(vm, result, "blocks",  (int64_t) s.st_blocks);
    table_put_int(vm, result, "atime",   (int64_t) s.st_atime);
    table_put_int(vm, result, "mtime",   (int64_t) s.st_mtime);
    table_put_int(vm, result, "ctime",   (int64_t) s.st_ctime);

    const char* type = "other";
    if (S_ISREG(s.st_mode))       type = "file";
    else if (S_ISDIR(s.st_mode))  type = "dir";
    else if (S_ISCHR(s.st_mode))  type = "chr";
    else if (S_ISBLK(s.st_mode))  type = "blk";
    else if (S_ISFIFO(s.st_mode)) type = "fifo";
    else if (S_ISSOCK(s.st_mode)) type = "sock";
    mcsh_table_add(&vm->logger, result, mcsh_value_new("type"),
                                        mcsh_value_new(type));
  }
  maybe_assign(bb->output, result);
  bb->status->code = MCSH_OK;
  return true;
}

/** The symbol name of an errno value, e.g. "ENOENT".  Values not
    listed here are returned as "errno=N". */
static const char*
errno_symbol(int e)
{
  static char other[32];
  switch (e)
  {
    case EPERM:     return "EPERM";
    case ENOENT:    return "ENOENT";
    case EIO:       return "EIO";
    case EBADF:     return "EBADF";
    case EACCES:    return "EACCES";
    case EEXIST:    return "EEXIST";
    case ENOTDIR:   return "ENOTDIR";
    case EISDIR:    return "EISDIR";
    case EINVAL:    return "EINVAL";
    case ENAMETOOLONG: return "ENAMETOOLONG";
    case ELOOP:     return "ELOOP";
    case ENOTEMPTY: return "ENOTEMPTY";
    default:
      snprintf(other, sizeof(other), "errno=%i", e);
      return other;
  }
}

static inline void
table_put_int(mcsh_vm* vm, mcsh_value* table,
              const char* key, int64_t value)
{
  mcsh_table_add(&vm->logger, table,
                 mcsh_value_new(key),
                 mcsh_value_new(value));
}

static bool
builtin_sh(mcsh_bb* bb)
{
  valgrind_assert(bb->args->size > 1);
  // Replace arg 0:
  bb->args->data[0] =
    mcsh_value_new_string("sh -c '");
  // Arguments such as 3 are numbers: use their text
  for (size_t i = 1; i < bb->args->size; i++)
  {
    mcsh_value* v = bb->args->data[i];
    if (v->type != MCSH_VALUE_STRING)
    {
      buffer B;
      buffer_init(&B, 32);
      mcsh_value_buffer(NULL, v, &B);
      bb->args->data[i] = mcsh_value_new_string(B.data);
      buffer_finalize(&B);
    }
  }
  // Append end quote to args...
  mcsh_value end_quote;
  mcsh_value_init_string(&end_quote, "'");
  list_array_add(bb->args, &end_quote);
  char* cmd = list_array_join_values(bb->args, " ");
  int rc = system(cmd);
  // The program's exit code (not the raw wait status).  $? reads it.
  int code = WIFEXITED(rc) ? WEXITSTATUS(rc) : 128 + WTERMSIG(rc);
  bb->module->vm->exit_code_last = code;
  mcsh_value* result = mcsh_value_new_int(code);
  free(cmd);
  maybe_assign(bb->output, result);
  return true;
}

static bool
builtin_list_create(mcsh_bb* bb)
{
  // list a b c: the words after the command name are the initial items
  mcsh_logger* logger = &bb->module->vm->logger;
  size_t n = list_array_size(bb->args) - 1;
  mcsh_value* result = mcsh_value_new_list_sized(bb->module->vm, n);
  for (size_t i = 1; i <= n; i++)
  {
    mcsh_value* item = bb->args->data[i];
    mcsh_resolve(item);
    mcsh_value_grab(logger, item);
    list_array_add(result->list, item);
  }
  maybe_assign(bb->output, result);
  return true;
}

static bool
builtin_table_create(mcsh_bb* bb)
{
  mcsh_value* result = mcsh_value_new_table(bb->module->vm, 8);
  maybe_assign(bb->output, result);
  return true;
}

static bool
builtin_get(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;

  mcsh_value* container = bb->args->data[1];
  mcsh_value* index = bb->args->data[2];
  mcsh_resolve(index);

  LOG(MCSH_LOG_BUILTIN, MCSH_INFO,
      "builtin get: %i %p\n", container->type, container);

  switch (container->type)
  {
    case MCSH_VALUE_LIST:
      int64_t i;
      mcsh_value_integer(index, &i);
      LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "GET: index=%"PRId64"\n", i);
      list_array* L = container->list;
      CHECK(i >= 0, "get(): index < 0");
      CHECK((uint64_t) i < L->size, "get(): index too big");
      mcsh_value* result = L->data[i];
      maybe_assign(bb->output, result);
      break;
    default:
      printf("get(): given invalid container value.\n");
      return false;
  }
  return true;
}

static bool
builtin_split(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_DEBUG, "split...");
  mcsh_value* result = mcsh_value_new_list(bb->module->vm);
  list_array* L = result->list;
  mcsh_value* target    = bb->args->data[1];
  mcsh_value* delimiter = bb->args->data[2];
  mcsh_resolve(target);
  mcsh_resolve(delimiter);
  valgrind_assert(target   ->type == MCSH_VALUE_STRING);
  valgrind_assert(delimiter->type == MCSH_VALUE_STRING);
  char* s = target->string;
  char* d = delimiter->string;
  char* t = alloca(strlen(s+1));  // Temporary space
  char* p = s;  // Moving start pointer through target s
  char* q;      // Next match
  int count = 0;
  mcsh_value* value;
  while (true)
  {
    q = strstr(p, d);
    if (q == NULL) break;
    strlcpyj(t, p, q-p+1);
    LOG(MCSH_LOG_BUILTIN, MCSH_DEBUG, "%i: '%s'", count, t);
    value = mcsh_value_new_string(t);
    list_array_add(L, value);
    mcsh_value_grab(logger, value);
    p = q+1;
    count++;
  }
  if (strlen(p) > 0)
  {
    LOG(MCSH_LOG_BUILTIN, MCSH_DEBUG, "%i: '%s'", count, p);
    value = mcsh_value_new_string(p);
    list_array_add(L, value);
    mcsh_value_grab(logger, value);
  }

  maybe_assign(bb->output, result);
  return true;
}

static bool
builtin_join(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "JOIN");
  mcsh_value* target    = bb->args->data[1];
  mcsh_value* delimiter = bb->args->data[2];
  mcsh_resolve(target);
  mcsh_resolve(delimiter);
  valgrind_assert(target   ->type == MCSH_VALUE_LIST);
  valgrind_assert(delimiter->type == MCSH_VALUE_STRING);
  list_array* L = target->list;
  char* d = delimiter->string;
  buffer B;
  buffer_init(&B, L->size);
  mcsh_join_list_to_buffer(logger, L, d, &B);
  mcsh_value* result =
    mcsh_value_new_string(B.data);
  maybe_assign(bb->output, result);
  return true;
}

static bool
builtin_find(mcsh_bb* bb)
{
  // printf("FIND\n");
  EXCEPTION_ARGC_EQ(2);
  mcsh_value* haystack = bb->args->data[1];
  mcsh_resolve(haystack);
  // A bare number such as 0123 is an int, which has no string
  TYPE_CHECK(haystack, MCSH_VALUE_STRING, bb->status, "find", 1,
             "haystack must be a string; quote it, e.g. \"0123\"");
  mcsh_value* needle = bb->args->data[2];
  mcsh_resolve(needle);
  TYPE_CHECK(needle, MCSH_VALUE_STRING, bb->status, "find", 2,
             "needle must be a string; quote it, e.g. \"0\"");
  char* h = haystack->string;
  char* n = needle  ->string;
  char* p = strstr(h, n);
  mcsh_value* result;
  if (p == NULL)
  {
    result = mcsh_value_new_int(-1);
  }
  else
  {
    size_t z = p - h;
    // printf("found: %zi\n", z);
    result = mcsh_value_new_int(z);
  }
  maybe_assign(bb->output, result);
  bb->status->code = MCSH_OK;
  return true;
}

/** tilde PATH: if PATH is $HOME or below it, replace the $HOME part
    with ~, e.g. /home/me/proj -> ~/proj.  Other paths are returned
    unchanged.  The match is on whole path components, so /home/mex
    is not under /home/me. */
static bool
builtin_tilde(mcsh_bb* bb)
{
  if (bb->args->size != 2)
    RAISE(bb->status, NULL, 0, "mcsh.invalid_arguments",
          "tilde requires 1 argument, given %zi", bb->args->size - 1);
  mcsh_value* path = bb->args->data[1];
  mcsh_resolve(path);

  buffer B;
  buffer_init(&B, 64);
  mcsh_value_buffer(&bb->module->vm->logger, path, &B);
  const char* p = B.data;

  // An empty or "/" HOME would match everything: leave paths alone
  const char* home = getenv("HOME");
  size_t hl = (home == NULL) ? 0 : strlen(home);
  bool under_home = hl > 1 && strncmp(p, home, hl) == 0 &&
                    (p[hl] == '\0' || p[hl] == '/');

  mcsh_value* result;
  if (under_home)
    result = mcsh_value_new_stringv("~%s", p + hl);
  else
    result = mcsh_value_new_string(p);
  buffer_finalize(&B);

  maybe_assign(bb->output, result);
  bb->status->code = MCSH_OK;
  return true;
}

static const char*
fn_kind_name(mcsh_fn_type type)
{
  switch (type)
  {
    case MCSH_FN_INPLACE: return "inplace";
    case MCSH_FN_MACRO:   return "macro";
    default:              return "function";
  }
}

/** True if path names a regular file that this process may execute */
static bool
is_executable_file(const char* path)
{
  struct stat s;
  return stat(path, &s) == 0 && S_ISREG(s.st_mode) &&
         access(path, X_OK) == 0;
}

/** Find name as a shell does: a name with a '/' is taken as it is;
    otherwise each directory in $PATH is tried in order, and an empty
    entry means the current directory.  found receives the first
    executable match. */
static bool
path_find_executable(const char* name, char* found, size_t size)
{
  if (strchr(name, '/') != NULL)
  {
    snprintf(found, size, "%s", name);
    return is_executable_file(found);
  }
  const char* path = getenv("PATH");
  if (path == NULL) return false;
  const char* p = path;
  while (true)
  {
    const char* end = strchr(p, ':');
    size_t len = (end == NULL) ? strlen(p) : (size_t) (end - p);
    char dir[PATH_MAX];
    if (len == 0)
      strcpy(dir, ".");
    else
    {
      size_t n = (len < PATH_MAX) ? len : PATH_MAX - 1;
      memcpy(dir, p, n);
      dir[n] = '\0';
    }
    snprintf(found, size, "%s/%s", dir, name);
    if (is_executable_file(found)) return true;
    if (end == NULL) break;
    p = end + 1;
  }
  return false;
}

/** True if NAME names a program that can be run: a name with a / must
    be executable, otherwise it is searched for in $PATH */
bool
mcsh_find_program(const char* name)
{
  char found[PATH_MAX];
  return path_find_executable(name, found, sizeof(found));
}

/** which NAME...: for each name, report "NAME: keyword" for a keyword,
    "NAME: function" (or inplace, or macro) for a defined callable,
    or "NAME: builtin" for a builtin command; otherwise print the
    executable found in $PATH,
    or "NAME: not found".  The result is the number of names not
    found. */
static bool
builtin_which(mcsh_bb* bb)
{
  mcsh_vm* vm = bb->module->vm;
  int not_found = 0;
  for (size_t i = 1; i < bb->args->size; i++)
  {
    buffer B;
    buffer_init(&B, 64);
    mcsh_value_buffer(&vm->logger, bb->args->data[i], &B);
    const char* name = B.data;

    mcsh_value* f = NULL;
    if (mcsh_is_keyword(name))
      printf("%s: keyword\n", name);
    else if (mcsh_stack_search(&vm->logger, vm->stack.current, name, &f) &&
        f->type == MCSH_VALUE_FUNCTION)
    {
      printf("%s: %s\n", name, fn_kind_name(f->function->type));
      mcsh_signature_print(&f->function->signature);
      mcsh_block_print(f->function->block, 0);
      printf("\n");
    }
    else if (mcsh_builtins_has(name))
      printf("%s: builtin\n", name);
    else
    {
      char found[PATH_MAX];
      if (path_find_executable(name, found, sizeof(found)))
        printf("%s\n", found);
      else
      {
        printf("%s: not found\n", name);
        not_found++;
      }
    }
    buffer_finalize(&B);
  }
  maybe_assign(bb->output, mcsh_value_new_int(not_found));
  bb->status->code = MCSH_OK;
  return true;
}

/** Format the builtin's arguments (FORMAT ARGS...) into out */
static bool
builtin_format_args(mcsh_bb* bb, buffer* out)
{
  if (bb->args->size < 2)
    RAISE(bb->status, NULL, 0, "mcsh.printf",
          "requires a format string");
  mcsh_value* fmt = bb->args->data[1];
  mcsh_resolve(fmt);
  TYPE_CHECK(fmt, MCSH_VALUE_STRING, bb->status, "printf", 1,
             "format must be a string");
  size_t n = bb->args->size - 2;
  mcsh_value** args = malloc(sizeof(mcsh_value*) * (n + 1));
  for (size_t i = 0; i < n; i++)
  {
    mcsh_value* v = bb->args->data[i + 2];
    mcsh_resolve(v);
    args[i] = v;
  }
  mcsh_format(&bb->module->vm->logger, fmt->string, args, n,
              out, bb->status);
  free(args);
  return true;
}

/** printf FORMAT ARGS...: print the formatted text */
static bool
builtin_printf(mcsh_bb* bb)
{
  buffer B;
  buffer_init(&B, 64);
  builtin_format_args(bb, &B);
  if (bb->status->code == MCSH_OK)
    printf("%s", B.data);
  buffer_finalize(&B);
  return true;
}

/** sprintf FORMAT ARGS... and %: the formatted text, as a string */
static bool
builtin_sprintf(mcsh_bb* bb)
{
  buffer B;
  buffer_init(&B, 64);
  builtin_format_args(bb, &B);
  if (bb->status->code == MCSH_OK)
    maybe_assign(bb->output, mcsh_value_new_string(B.data));
  buffer_finalize(&B);
  return true;
}

static bool sort_type_check(mcsh_bb* bb, list_array* L,
                            mcsh_value_type* type);

static int cmp_value_int(const void* a0, const void* a1);
static int cmp_value_str(const void* a0, const void* a1);

static bool
builtin_sort(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(1);
  mcsh_value* target = bb->args->data[1];
  mcsh_resolve(target);
  EXCEPTION_SUBARG_TYPE("sort", target, MCSH_VALUE_LIST, 1);

  list_array* L = target->list;
  if (list_array_size(L) == 0) goto done;

  mcsh_value_type type = MCSH_VALUE_NULL;
  sort_type_check(bb, L, &type);
  PROPAGATE(bb->status);

  switch (type)
  {
    case MCSH_VALUE_INT:
      qsort(L->data, L->size, sizeof(void*), cmp_value_int);
      break;
    case MCSH_VALUE_STRING:
      qsort(L->data, L->size, sizeof(void*), cmp_value_str);
      break;
    default:
      RAISE(bb->status, NULL, 0, "mcsh.type",
            "sort: list not of sortable type!");
  }

  done:
  bb->status->code = MCSH_OK;
  return true;
}

static bool
sort_type_check(mcsh_bb* bb, list_array* L, mcsh_value_type* type)
{
  mcsh_value* v0 = list_array_get(L, 0);
  mcsh_value_type t0 = v0->type;
  for (size_t i = 0; i < list_array_size(L); i++)
  {
    mcsh_value* v = list_array_get(L, i);
    RAISE_IF(v->type != t0, bb->status, NULL, 0, "mcsh.type",
             "sort: list not of consistent type in entry %zi", i);
  }
  *type = t0;
  return true;
}

/** For qsort() */
static int
cmp_value_int(const void* a0, const void* a1)
{
  mcsh_value* v0 = *(mcsh_value**) a0;
  mcsh_value* v1 = *(mcsh_value**) a1;
  return (v0->integer - v1->integer);
}

/** For qsort() */
static int
cmp_value_str(const void* a0, const void* a1)
{
  mcsh_value* v0 = *(mcsh_value**) a0;
  mcsh_value* v1 = *(mcsh_value**) a1;
  return strcmp(v0->string, v1->string);
}

static bool
builtin_substring(mcsh_bb* bb)
{
  mcsh_value* target = bb->args->data[1];
  mcsh_resolve(target);
  mcsh_value* start = bb->args->data[2];
  mcsh_resolve(start);
  mcsh_value* end = bb->args->data[3];
  mcsh_resolve(end);

  char* t = target->string;
  int64_t p0, p1;
  mcsh_value_integer(start, &p0);
  mcsh_value_integer(end,   &p1);
  mcsh_value* result;
  if (p1 < p0) p1 = p0;
  int r_length = p1-p0+1;
  char r[r_length];
  strlcpyj(r, t+p0, r_length);
  result = mcsh_value_new_string(r);

  maybe_assign(bb->output, result);
  bb->status->code = MCSH_OK;
  return true;
}

static bool
builtin_import(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(1);
  mcsh_value* target = bb->args->data[1];
  mcsh_resolve(target);
  valgrind_assert(target->type == MCSH_VALUE_STRING);
  char* t = target->string;
  mcsh_import(bb->module, t, bb->output, bb->status);
  maybe_assign(bb->output, &mcsh_null);
  return true;
}

static bool
builtin_source(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(1);
  mcsh_value* target = bb->args->data[1];
  mcsh_resolve(target);
  valgrind_assert(target->type == MCSH_VALUE_STRING);
  char* t = target->string;
  mcsh_source(bb->module, t, bb->output, bb->status);
  maybe_assign(bb->output, &mcsh_null);
  return true;
}

static bool
builtin_eval(mcsh_bb* bb)
{
  buffer b;
  buffer_init(&b, bb->args->size * 32);
  for (size_t i = 1; i < bb->args->size; i++)
  {
    mcsh_value* target = bb->args->data[i];
    mcsh_resolve(target);
    valgrind_assert(target->type == MCSH_VALUE_STRING);
    char* t = target->string;
    buffer_cat(&b, t);
    buffer_catc(&b, ' ');
  }

  mcsh_eval(bb->module, b.data, bb->output, bb->status);
  buffer_finalize(&b);
  maybe_assign(bb->output, &mcsh_null);
  return true;
}

static bool
builtin_break(mcsh_bb* bb)
{
  bb->status->code = MCSH_BREAK;
  return true;
}

static bool
builtin_continue(mcsh_bb* bb)
{
  bb->status->code = MCSH_CONTINUE;
  return true;
}

static bool
builtin_sleep(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(1);
  mcsh_value* value = bb->args->data[1];
  mcsh_resolve(value);
  double d;
  bool b = mcsh_to_float(&d, value, bb->status);
  valgrind_assert(b);
  if (bb->status->code != MCSH_OK) return true;

  int    wholes   = (int) d;
  double fraction = d - (double) wholes;
  int    nanos    = (int) (fraction * 1000 * 1000 * 1000);  // 10^9
  struct timespec t;
  t.tv_sec  = wholes;
  t.tv_nsec = nanos;
  nanosleep(&t, NULL);
  maybe_assign(bb->output, &mcsh_null);
  return true;
}

static bool
builtin_clock(mcsh_bb* bb)
{
  /* ARG_CHECK(1); */
  /* mcsh_value* value = bb->args->data[1]; */
  /* mcsh_resolve(value); */

  time_t t = time(NULL);
  mcsh_value* result = mcsh_value_new_int(t);

  maybe_assign(bb->output, result);
  return true;
}

static bool
builtin_bang(mcsh_bb* bb)
{
  mcsh_vm* vm = bb->module->vm;
  mcsh_logger* logger = &vm->logger;

  int n = bb->args->size;
  char** a = malloc(sizeof(char*) * n);
  buffer B;
  buffer_init(&B, 32);
  mcsh_value_buffer(logger, bb->args->data[1], &B);
  char* cmd = buffer_dup(&B);
  LOG(MCSH_LOG_BUILTIN, MCSH_DEBUG, "cmd: %s", cmd);
  int i = 2;
  a[0] = cmd;
  for ( ; i < n; i++)
  {
    buffer_reset(&B);
    mcsh_value_buffer(logger, bb->args->data[i], &B);
    a[i-1] = buffer_dup(&B);
    LOG(MCSH_LOG_BUILTIN, MCSH_DEBUG, "arg %i: %s", i-1, a[i-1]);
  }
  a[i-1] = NULL;

  logger->show_pid = true;

  mcsh_exec(bb->module,
            cmd,
            a,
            bb->output,
            bb->status);

  return true;
}

/** The job slot (1..MCSH_JOBS_MAX) that has pid, or 0 */
static int
job_slot_for_pid(mcsh_vm* vm, pid_t pid)
{
  for (int i = 1; i <= MCSH_JOBS_MAX; i++)
    if (vm->jobs[i].pid == pid)
      return i;
  return 0;
}

/** Record whether background jobs have finished (without waiting) */
static void
jobs_reap(mcsh_vm* vm)
{
  for (int i = 1; i <= MCSH_JOBS_MAX; i++)
  {
    mcsh_job* job = &vm->jobs[i];
    if (job->pid == 0 || job->done)
      continue;
    int wstatus;
    if (waitpid(job->pid, &wstatus, WNOHANG) == job->pid)
    {
      job->done = true;
      job->exit_code = WIFSIGNALED(wstatus) ? 128 + WTERMSIG(wstatus)
                                            : WEXITSTATUS(wstatus);
    }
  }
}

/** Add a new job, in the lowest free slot.  False if there is none. */
static bool
job_add(mcsh_vm* vm, pid_t pid)
{
  for (int i = 1; i <= MCSH_JOBS_MAX; i++)
    if (vm->jobs[i].pid == 0)
    {
      vm->jobs[i].pid = pid;
      vm->jobs[i].done = false;
      vm->jobs[i].exit_code = 0;
      return true;
    }
  return false;
}

bool
mcsh_job_word(mcsh_vm* vm, const char* text, int64_t* pid)
{
  if (text[0] != '%' || text[1] == '\0')
    return false;
  int64_t n = 0;
  for (const char* p = text + 1; *p != '\0'; p++)
  {
    if (*p < '0' || *p > '9')
      return false;
    n = n * 10 + (*p - '0');
    if (n > MCSH_JOBS_MAX)
      return false;
  }
  if (n == 0 || vm->jobs[n].pid == 0)
    return false;
  *pid = vm->jobs[n].pid;
  return true;
}

static bool
builtin_bg(mcsh_bb* bb)
{
  mcsh_logger* logger = &bb->module->vm->logger;
  mcsh_stmts stmts;
  mcsh_stmt stmt;
  stmt.module = bb->module;
  stmt.parent = NULL;
  list_array_init(&stmt.things, bb->args->size);
  stmt.line = 0;
  list_array_init(&stmts.stmts, 1);
  list_array_add(&stmts.stmts, &stmt);
  for (size_t i = 1; i < bb->args->size; i++)
  {
    LOG(MCSH_LOG_BUILTIN, MCSH_INFO, "bg: %i", i);
    mcsh_thing* thing = mcsh_thing_token_new_value(bb->module,
                                                   bb->args->data[i]);
    list_array_add(&stmt.things, thing);
  }

  logger->show_pid = true;

  mcsh_bg(bb->module,
          &stmts,
          bb->output,
          bb->status);

  mcsh_value* pidv = *bb->output;
  pid_t pid = pidv->integer;

  if (! job_add(bb->module->vm, pid))
    RAISE(bb->status, NULL, 0, "mcsh.jobs",
          "too many background jobs (limit %i)", MCSH_JOBS_MAX);

  LOG(MCSH_LOG_BUILTIN, MCSH_WARN, "mcsh_bg: done.");

  // free

  return true;
}

/** Exit code of a job from its wait status: a job killed by a signal gives
    128 + the signal, as in zsh */
static int
job_exit_code(int wstatus)
{
  return WIFSIGNALED(wstatus) ? 128 + WTERMSIG(wstatus)
                              : WEXITSTATUS(wstatus);
}

/** Finish a job that has finished: its exit code is the result, and the
    job is removed from the table */
static bool
job_finish(mcsh_bb* bb, int slot)
{
  mcsh_job* job = &bb->module->vm->jobs[slot];
  int exit_code = job->exit_code;
  job->pid = 0;
  job->done = false;
  maybe_assign(bb->output, mcsh_value_new_int(exit_code));
  bb->status->code = MCSH_OK;
  return true;
}

/** wait with no arguments: wait for all running jobs.  Returns as soon as
    a job returns non-zero (its exit code, which is also removed; the other
    jobs keep running), or 0 once all have returned zero. */
static bool
builtin_wait_all(mcsh_bb* bb)
{
  mcsh_vm* vm = bb->module->vm;
  // A job that finished earlier and failed is reported first
  for (int i = 1; i <= MCSH_JOBS_MAX; i++)
    if (vm->jobs[i].pid != 0 && vm->jobs[i].done && vm->jobs[i].exit_code != 0)
      return job_finish(bb, i);
  while (true)
  {
    int running = 0;
    for (int i = 1; i <= MCSH_JOBS_MAX; i++)
      if (vm->jobs[i].pid != 0 && ! vm->jobs[i].done)
        running++;
    if (running == 0)
      break;
    int wstatus;
    pid_t pid = waitpid(-1, &wstatus, 0);
    if (pid < 0)
      break;
    int slot = job_slot_for_pid(vm, pid);
    if (slot == 0)
      continue;
    vm->jobs[slot].done = true;
    vm->jobs[slot].exit_code = job_exit_code(wstatus);
    if (vm->jobs[slot].exit_code != 0)
      return job_finish(bb, slot);
  }
  // All jobs returned zero: remove them
  for (int i = 1; i <= MCSH_JOBS_MAX; i++)
    if (vm->jobs[i].pid != 0)
    {
      vm->jobs[i].pid = 0;
      vm->jobs[i].done = false;
    }
  maybe_assign(bb->output, mcsh_value_new_int(0));
  bb->status->code = MCSH_OK;
  return true;
}

/** wait PID or wait %N: wait for the job, return its exit code, and remove
    it.  A job killed by a signal gives 128 + the signal, as in zsh.
    With no argument, wait for all jobs (see builtin_wait_all). */
static bool
builtin_wait(mcsh_bb* bb)
{
  if (bb->args->size == 1)
    return builtin_wait_all(bb);
  if (bb->args->size != 2)
    RAISE(bb->status, NULL, 0, "mcsh.jobs",
          "wait takes one job or pid, or none");
  mcsh_vm* vm = bb->module->vm;
  mcsh_value* value = bb->args->data[1];
  mcsh_resolve(value);
  int64_t pid = 0;
  if (value->type == MCSH_VALUE_STRING)
  {
    if (! mcsh_job_word(vm, value->string, &pid))
      RAISE(bb->status, NULL, 0, "mcsh.jobs",
            "wait: no such job: %s", value->string);
  }
  else if (! mcsh_value_integer(value, &pid))
    RAISE(bb->status, NULL, 0, "mcsh.jobs", "wait: not a job or pid");
  int slot = job_slot_for_pid(vm, (pid_t) pid);
  if (slot == 0)
    RAISE(bb->status, NULL, 0, "mcsh.jobs",
          "wait: no such job: %" PRId64, pid);
  mcsh_job* job = &vm->jobs[slot];
  if (! job->done)
  {
    int wstatus;
    waitpid(job->pid, &wstatus, 0);
    job->exit_code = job_exit_code(wstatus);
  }
  return job_finish(bb, slot);
}

/** jobs: report finished jobs (and remove them), then list the running ones
    as [N] pid */
static bool
builtin_jobs(mcsh_bb* bb)
{
  EXCEPTION_ARGC_EQ(0);
  mcsh_vm* vm = bb->module->vm;
  jobs_reap(vm);
  for (int i = 1; i <= MCSH_JOBS_MAX; i++)
  {
    mcsh_job* job = &vm->jobs[i];
    if (job->pid == 0)
      continue;
    if (job->done)
    {
      printf("[%i]  done %i  %i\n", i, job->exit_code, job->pid);
      job->pid = 0;
      job->done = false;
    }
    else
      printf("[%i]  running  %i\n", i, job->pid);
  }
  bb->status->code = MCSH_OK;
  return true;
}

/**
   set environment variables
   export NAME=VALUE... and export NAME...:
   NAME=VALUE sets the variable to VALUE
   NAME alone sets it to the current value of the variable NAME
*/
static bool
builtin_export(mcsh_bb* bb)
{
  mcsh_vm* vm = bb->module->vm;
  if (bb->args->size < 2)
    RAISE(bb->status, NULL, 0, "mcsh.env",
          "env requires NAME=VALUE or NAME");
  for (size_t i = 1; i < bb->args->size; i++)
  {
    mcsh_value* arg = bb->args->data[i];
    mcsh_resolve(arg);
    buffer B;
    buffer_init(&B, 64);
    mcsh_value_buffer(&vm->logger, arg, &B);
    char* eq = strchr(B.data, '=');
    if (eq != NULL)
    {
      // NAME=VALUE
      if (eq == B.data)
      {
        buffer_finalize(&B);
        RAISE(bb->status, NULL, 0, "mcsh.env", "env: no name before '='");
      }
      *eq = '\0';
      setenv(B.data, eq + 1, 1);
    }
    else
    {
      // NAME: the current value of the MCSH variable NAME
      mcsh_value* value = NULL;
      if (! mcsh_stack_search(&vm->logger, vm->stack.current, B.data, &value))
      {
        // Build the message before B is freed
        char message[256];
        snprintf(message, sizeof(message),
                 "export: no variable named '%s'", B.data);
        buffer_finalize(&B);
        RAISE(bb->status, NULL, 0, "mcsh.env", "%s", message);
      }
      buffer V;
      buffer_init(&V, 64);
      mcsh_value_buffer(&vm->logger, value, &V);
      setenv(B.data, V.data, 1);
      buffer_finalize(&V);
    }
    buffer_finalize(&B);
  }
  bb->status->code = MCSH_OK;
  return true;
}

static void
builtins_add()
{
  table_add(mcsh.builtins, ":",         builtin_noop);
  table_add(mcsh.builtins, "+",         builtin_plus);
  table_add(mcsh.builtins, "-",         builtin_minus);
  table_add(mcsh.builtins, "++",        builtin_incr);
  table_add(mcsh.builtins, "$",         builtin_expr);
  table_add(mcsh.builtins, "=",         builtin_set);
  table_add(mcsh.builtins, ":=",        builtin_set_if_undefined);
  table_add(mcsh.builtins, "default",   builtin_set_if_undefined);
  table_add(mcsh.builtins, "drop",      builtin_drop);
  table_add(mcsh.builtins, "global",    builtin_global);
  table_add(mcsh.builtins, "public",    builtin_public);
  table_add(mcsh.builtins, "signature", builtin_signature);
  table_add(mcsh.builtins, "shift",     builtin_shift);
  table_add(mcsh.builtins, "function",  builtin_function);
  table_add(mcsh.builtins, "?",         builtin_doc);
  table_add(mcsh.builtins, "inplace",   builtin_function);
  table_add(mcsh.builtins, "macro",     builtin_function);
  table_add(mcsh.builtins, "open",      builtin_open);
  table_add(mcsh.builtins, "close",     builtin_close);
  table_add(mcsh.builtins, "print",     builtin_print);
  table_add(mcsh.builtins, ">",         builtin_print);  // alias for print
  table_add(mcsh.builtins, "<<",        builtin_read);
  table_add(mcsh.builtins, "<",         builtin_read_stdin);
  table_add(mcsh.builtins, ">>",        builtin_write);
  table_add(mcsh.builtins, "flush",     builtin_flush);
  table_add(mcsh.builtins, "type",      builtin_type);
  table_add(mcsh.builtins, "as",        builtin_as);
  table_add(mcsh.builtins, "string",    builtin_string);
  table_add(mcsh.builtins, "find",      builtin_find);
  table_add(mcsh.builtins, "tilde",     builtin_tilde);
  table_add(mcsh.builtins, "which",     builtin_which);
  table_add(mcsh.builtins, "printf",    builtin_printf);
  table_add(mcsh.builtins, "sprintf",   builtin_sprintf);
  table_add(mcsh.builtins, "%",         builtin_sprintf);
  table_add(mcsh.builtins, "sort",      builtin_sort);
  table_add(mcsh.builtins, "substring", builtin_substring);
  table_add(mcsh.builtins, "sh",        builtin_sh);
  table_add(mcsh.builtins, "list",      builtin_list_create);
  table_add(mcsh.builtins, "table",     builtin_table_create);
  table_add(mcsh.builtins, "get",       builtin_get);
  table_add(mcsh.builtins, "split",     builtin_split);
  table_add(mcsh.builtins, "join",      builtin_join);
  table_add(mcsh.builtins, "import",    builtin_import);
  table_add(mcsh.builtins, ".",         builtin_source);
  table_add(mcsh.builtins, "eval",      builtin_eval);
  table_add(mcsh.builtins, "break",     builtin_break);
  table_add(mcsh.builtins, "continue",  builtin_continue);
  table_add(mcsh.builtins, "os",        builtin_os);
  table_add(mcsh.builtins, "cd",        builtin_cd);
  table_add(mcsh.builtins, "sleep",     builtin_sleep);
  table_add(mcsh.builtins, "clock",     builtin_clock);
  table_add(mcsh.builtins, "!",         builtin_bang);
  table_add(mcsh.builtins, "bg",        builtin_bg);
  table_add(mcsh.builtins, "wait",      builtin_wait);
  table_add(mcsh.builtins, "jobs",      builtin_jobs);
  table_add(mcsh.builtins, "export",    builtin_export);
  table_add(mcsh.builtins, "exit",      builtin_exit);
}

void
mcsh_builtins_finalize()
{
  table_free(mcsh.builtins);
}
