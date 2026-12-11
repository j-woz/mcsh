
/**
   MCSH H
*/

#pragma once

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1  // for asprintf(), vasprintf()
#endif
#include <stdlib.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <unistd.h>

#include "buffer.h"
#include "list-array.h"
#include "list_i.h"
#include "log.h"
#include "strmap.h"
#include "table.h"

typedef struct mcsh_stmts mcsh_stmts;
typedef struct mcsh_module_s mcsh_module;

struct mcsh_stmts
{
  /// Contains items of mcsh_stmt:
  list_array stmts;
};

/** A block wraps a stmts */
typedef struct
{
  /// Starting line number:
  int id;
  int line;
  mcsh_stmts stmts;
} mcsh_block;

typedef enum
{
  /// Normal function:
  MCSH_FN_NORMAL,
  /// Hygeinic
  MCSH_FN_INPLACE,
  /// Unhygeinic
  MCSH_FN_MACRO
} mcsh_fn_type;

typedef struct mcsh_signature_s mcsh_signature;

/* Sync this with mcsh.c type_names[] */
/// Number of named types (size of enum + sentinel)
#define MCSH_TYPE_COUNT 14
typedef enum
{
  MCSH_VALUE_NULL        =  0,
  MCSH_VALUE_STRING      =  1,
  MCSH_VALUE_INT         =  2,
  MCSH_VALUE_FLOAT       =  3,
  MCSH_VALUE_LIST        =  4,
  MCSH_VALUE_TABLE       =  5,
  MCSH_VALUE_BLOCK       =  6,
  MCSH_VALUE_FUNCTION    =  7,
  MCSH_VALUE_MODULE      =  8,
  MCSH_VALUE_LINK        =  9,
  MCSH_VALUE_ACTIVATION  =  10,
  MCSH_VALUE_BOOL        =  11,
  MCSH_VALUE_ANY         =  1000
} mcsh_value_type;

bool mcsh_value_type_name(mcsh_value_type type, char* output);
bool mcsh_value_type_code(char* name, mcsh_value_type* type);

typedef enum
{
  MCSH_PROTO     = 0,
  MCSH_OK        = 1,
  MCSH_RETURN    = 2,
  MCSH_BREAK     = 3,  /// loop break
  MCSH_CONTINUE  = 4,  /// loop continue
  MCSH_EXIT      = 5,  /// user issued exit command
  MCSH_EXCEPTION = 6   /// user code triggered exception
} mcsh_code;

typedef struct mcsh_value_s     mcsh_value;
typedef struct mcsh_exception_s mcsh_exception;

/** Resulting status from a function call */
typedef struct
{
  mcsh_code code;
  mcsh_exception* exception;
  mcsh_value* value;
} mcsh_status;

typedef struct mcsh_function_s mcsh_function;

typedef struct mcsh_entry_s mcsh_entry;

typedef bool (*mcsh_activation_get)(mcsh_entry* entry,
                                    const char* name,
                                    mcsh_value** output,
                                    mcsh_status* status);
typedef bool (*mcsh_activation_set)(mcsh_entry* entry,
                                    const char* name,
                                    mcsh_value* input,
                                    mcsh_status* status);

typedef struct
{
  mcsh_activation_get get;
  mcsh_activation_set set;
} mcsh_activation;

struct mcsh_value_s
{
  mcsh_value_type type;
  int refs;
  bool word_split;
  /// True if this value came from a source-level quoted string literal
  /// (e.g. "3"). Only set explicitly by to_value()'s literal branch;
  /// defaults false for every other value (including plain
  /// mcsh_value_new_string() calls elsewhere).
  bool quoted;
  union
  {
    char* string;
    int64_t integer;
    double number;
    list_array* list;
    struct table* table;
    mcsh_block* block;
    mcsh_function* function;
    mcsh_module* module;
    mcsh_value* link;
    mcsh_activation* activation;
  };
};

typedef struct
{
  char*           name;
  mcsh_value*     dflt;
  mcsh_value_type type;
  /// Documentation written name@{doc} in the source, or NULL
  char*           doc;
  /// True for a flag slot (declared with a leading '-', e.g. -v or
  /// -o=out): set by the token "-name" rather than positionally.  A flag
  /// of type bool is presence-only (the token sets it true, no value
  /// consumed); any other flag consumes the next token as its value.
  bool            flag;
} mcsh_slot;

struct mcsh_signature_s
{
  uint16_t   count;
  /// Are extra arguments allowed (a rest parameter, written NAME...
  /// or just ...) ?
  bool       extras;
  /// Name of the rest parameter, or NULL if it is anonymous (...)
  /// or if there is none.
  char*      rest;
  /// Description of the script, written -H "text" in its signature, or
  /// NULL.  Shown by the -h help.  Only a script's top-level signature
  /// has one.
  char*      description;
  /// Type that each rest argument must have; MCSH_VALUE_ANY if
  /// untyped.  Written NAME:TYPE...
  mcsh_value_type rest_type;
  mcsh_slot* slots;
};

struct mcsh_function_s
{
  mcsh_fn_type   type;
  char*          name;
  /// Documentation written name@{doc}, or NULL
  char*          doc;
  mcsh_signature signature;
  mcsh_block*    block;
};

typedef struct mcsh_stmt mcsh_stmt;

typedef enum
{
  MCSH_OP_IDENTITY = 1,
  MCSH_OP_STMTS    = 2,
  MCSH_OP_PLUS     = 3,
  MCSH_OP_MINUS    = 4,
  MCSH_OP_MULT     = 5,
  MCSH_OP_DIV      = 6,
  MCSH_OP_IDIV     = 7,
  MCSH_OP_MOD      = 8,
  MCSH_OP_NEG      = 9,
  MCSH_OP_NOT      = 10,
  MCSH_OP_BXOR     = 11,
  MCSH_OP_POW      = 12,
  MCSH_OP_EQ       = 100,
  MCSH_OP_NE       = 101,
  MCSH_OP_LT       = 102,
  MCSH_OP_GT       = 103,
  MCSH_OP_LE       = 104,
  MCSH_OP_GE       = 105,
  MCSH_OP_AND      = 106,
  MCSH_OP_OR       = 107,
  MCSH_OP_TERN     = 200,
  MCSH_OP_COMMA    = 300,
  MCSH_OP_ASSIGN   = 301
} mcsh_operator;

static UNUSED void
op_to_string(char* s, mcsh_operator op)
{
  switch (op)
  {
    case MCSH_OP_ASSIGN:
      strcpy(s, "=");
      break;
    case MCSH_OP_COMMA:
      strcpy(s, ",");
      break;
    case MCSH_OP_PLUS:
      strcpy(s, "+");
      break;
    case MCSH_OP_MINUS:
      strcpy(s, "-");
      break;
    case MCSH_OP_MULT:
      strcpy(s, "*");
      break;
    case MCSH_OP_DIV:
      strcpy(s, "/");
      break;
    case MCSH_OP_IDIV:
      strcpy(s, "%/");
      break;
    case MCSH_OP_MOD:
      strcpy(s, "%");
      break;
    case MCSH_OP_BXOR:
      strcpy(s, "^");
      break;
    case MCSH_OP_POW:
      strcpy(s, "**");
      break;
    case MCSH_OP_EQ:
      strcpy(s, "==");
      break;
    case MCSH_OP_NE:
      strcpy(s, "!=");
      break;
    case MCSH_OP_LT:
      strcpy(s, "<");
      break;
    case MCSH_OP_GT:
      strcpy(s, ">");
      break;
    case MCSH_OP_LE:
      strcpy(s, "<=");
      break;
    case MCSH_OP_GE:
      strcpy(s, ">=");
      break;
    case MCSH_OP_AND:
      strcpy(s, "&&");
      break;
    case MCSH_OP_OR:
      strcpy(s, "||");
      break;
    case MCSH_OP_NEG:
      strcpy(s, "-");
      break;
    case MCSH_OP_NOT:
      strcpy(s, "!");
      break;
    case MCSH_OP_TERN:
      strcpy(s, "?:");
      break;
    default:
      valgrind_fail_msg("bad op: %i\n", op);
  }
}

typedef struct
{
  char* text;
  /** True if this token came from a quoted string literal in source.
      Suppresses integer/float coercion in to_value. */
  bool quoted;
  /// Documentation written text@{doc} in the source, or NULL.
  /// The text field holds only the part before @{.
  char* doc;
} mcsh_token;

typedef struct
{
  mcsh_stmts stmts;
} mcsh_subcmd;

typedef struct
{
  mcsh_stmts stmts;
} mcsh_subfun;

typedef enum
{
  MCSH_THING_NULL,
  MCSH_THING_TOKEN,
  MCSH_THING_STMT,
  MCSH_THING_BLOCK,
  /** Substitute command: $(( cmd )) */
  MCSH_THING_SUBCMD,
  /** Substitute function: (( f $x )) */
  MCSH_THING_SUBFUN,
  MCSH_THING_MODULE
} mcsh_thing_type;

typedef union
{
  mcsh_token*  token;
  mcsh_stmt*   stmt;
  mcsh_block*  block;
  mcsh_subcmd* subcmd;
  mcsh_subfun* subfun;
  mcsh_module* module;
} mcsh_thing_data;

/// A Thing is a Token, Stmt, Block, SubCmd, SubFun, or Module
typedef struct mcsh_thing_s mcsh_thing;

struct mcsh_thing_s
{
  mcsh_thing_type type;
  mcsh_thing_data data;
  mcsh_thing*     parent;
  mcsh_module*    module;
};

struct mcsh_stmt
{
  mcsh_module* module;
  mcsh_thing* parent;
  /** contains items of mcsh_thing */
  list_array things;
  /// Line number in the user script
  int line;
};

typedef struct
{
  // May be NULL:
  mcsh_value* name;
  mcsh_value* value;
  /// True if value is text from the command line: it is converted to
  /// the type of the parameter it is bound to (int, float or bool).
  bool        text;
} mcsh_arg;

static inline void
mcsh_arg_init(mcsh_arg* arg, mcsh_value* name, mcsh_value* value)
{
  arg->name  = name;
  arg->value = value;
  arg->text  = false;
}

void mcsh_value_grab(mcsh_logger* logger, mcsh_value* value);

void mcsh_signature_init(mcsh_signature* sg, uint16_t count,
                         char** names, mcsh_value** dflts,
                         bool extras);

void mcsh_signature_print(mcsh_signature* sg);

void mcsh_signature_finalize(mcsh_signature* sg);

typedef struct
{
  uint16_t     count;
  char**       names;
  mcsh_value** values;
  list_array   extra_names;
  list_array   extra_values;
  /// The positional arguments in call order, as bound: not flags or
  /// name=value arguments.  List of mcsh_value*.  This is what $1,
  /// $@ and $* report.
  list_array   positional;
} mcsh_parameters;

/**
   sg : IN
   L  : IN  : List of mcsh_arg*
   P  : OUT

   Assigns arguments in L to signature sg,
   resulting in parameters P
*/
bool mcsh_parameterize(mcsh_signature* sg, list_array* L,
                       mcsh_parameters* P, mcsh_status* status);

bool mcsh_parameters_print(mcsh_parameters* P);

void mcsh_parameters_finalize(mcsh_parameters* P);

extern mcsh_value mcsh_null;

/** See also mcsh_value_debug() */
size_t mcsh_to_string(mcsh_logger* logger,
                      char* result, size_t max,
                      const mcsh_value* value);

/** Return true unless could not convert to int, then false */
bool mcsh_value_integer(mcsh_value* value, int64_t* output);

bool mcsh_to_float(double* result,
                   const mcsh_value* value,
                   mcsh_status* status);

bool mcsh_value_buffer(mcsh_logger* logger, const mcsh_value* value,
                       buffer* output);

/**
   Format values as printf does, with the conversions %d %i %u %x %X %o
   %c %f %e %g (with flags, width and precision), and %s for any value
   (its text).  %% is a percent sign.  The escapes \n \t \\ \" are
   processed in the format.  args are the values, in order; raises an
   exception if an argument does not fit its conversion, or the count is
   wrong.  Text is appended to out.
*/
bool mcsh_format(mcsh_logger* logger, const char* format,
                 mcsh_value** args, size_t nargs,
                 buffer* out, mcsh_status* status);

/// We assign numbers for debugging
typedef enum
{
  MCSH_NODE_TYPE_NONE   = 0,
  MCSH_NODE_TYPE_TOKEN  = 1,
  MCSH_NODE_TYPE_OP     = 2,
  MCSH_NODE_TYPE_PAIR   = 3,
  MCSH_NODE_TYPE_STMTS  = 4,
  MCSH_NODE_TYPE_BLOCK  = 5,
  MCSH_NODE_TYPE_SUBCMD = 6,
  MCSH_NODE_TYPE_SUBFUN = 7,
  MCSH_NODE_TYPE_TAG    = 8,
  /// Function call in expr syntax: children[0]=name, children[1..]=args
  MCSH_NODE_TYPE_CALL   = 9
} mcsh_node_type;

typedef struct
{
  mcsh_node_type type;
  /** children are:
      if   type==TOKEN: char*
      else node
  */
  list_array children;
  /// Line number in user script
  int line;
  /// For TOKEN nodes: source-level quoted-string-literal marker.
  bool quoted;
} mcsh_node;

typedef enum
{
  MCSH_EXPR_TYPE_TOKEN,
  MCSH_EXPR_TYPE_OP,
  MCSH_EXPR_TYPE_STMTS,
  /// Function call: children[0]=name (char*), children[1..]=arg exprs
  MCSH_EXPR_TYPE_CALL
} mcsh_expr_type;

typedef struct
{
  mcsh_expr_type type;
  mcsh_operator op;
  list_array children;
  /// For TOKEN exprs: source-level quoted-string-literal marker.
  bool quoted;
} mcsh_expr;

typedef enum
{
  MCSH_PARSE_NONE,
  MCSH_PARSE_START,
  MCSH_PARSE_OK,
  MCSH_PARSE_FAIL
} mcsh_parse_status;

typedef struct
{
  /// Source filename or equivalent for parser text:
  char source[PATH_MAX];
  /// Symbolic name for parser text:
  char name[PATH_MAX];
  mcsh_parse_status status;
  mcsh_thing* target;
  /// Resulting node tree goes here:
  mcsh_node* output;
  /// A unique ID for each parsed item:
  int id;
  mcsh_logger* logger;
} mcsh_parse_state;

typedef struct mcsh_vm_s    mcsh_vm;
typedef struct mcsh_stack_s mcsh_stack;
typedef struct mcsh_data_s  mcsh_data;

bool mcsh_signature_parse_block(mcsh_module* module,
                                mcsh_signature* signature,
                                mcsh_block* sgtokens,
                                mcsh_status* status);

bool mcsh_signature_parse_values(mcsh_module* module,
                                 mcsh_signature* signature,
                                 list_array* values,
                                 mcsh_status* status);

struct mcsh_data_s
{
  struct table* specials;
};

struct mcsh_stack_s
{
  mcsh_vm* vm;
  mcsh_entry* current;
};

/** Background jobs, numbered from 1 as in zsh.  A slot is in use when its
    pid is not 0.  A finished job keeps its exit code until it is removed. */
#define MCSH_JOBS_MAX 64
typedef struct
{
  pid_t pid;
  bool done;
  int exit_code;
} mcsh_job;

struct mcsh_vm_s
{
  int id;
  /** Map from char* to mcsh_value* */
  struct table globals;
  unsigned int argc;
  char** argv;
  /** List of directories to search for imports
      Searches start at the end!
   */
  list_array path;
  mcsh_module* main;
  mcsh_data* data;
  mcsh_stack stack;
  mcsh_entry* entry_main;
  mcsh_job jobs[MCSH_JOBS_MAX + 1];   // slot 0 is not used
  mcsh_logger logger;
  int exit_code_last;

  // Settings:
  /** Allow execution: default true */
  bool execute;
};

struct mcsh_module_s
{
  mcsh_vm* vm;
  /// Source filename or equivalent for parser text
  char source[PATH_MAX];
  char name[PATH_MAX];
  // mcsh_parse_target parse_target;
  strmap vars;
  /// The next stmt to execute
  /// Note that this is only used for the interactive stdin module
  int instruction;
  mcsh_stmts stmts;
  mcsh_module* parent;
};

typedef enum
{
  // A module.  Not really an entry.
  MCSH_ENTRY_MODULE,
  // A normal stack frame
  MCSH_ENTRY_FRAME,
  // A sub-scope within a frame for inplace
  MCSH_ENTRY_SCOPE,
  // A sub-scope within a frame for macros
  MCSH_ENTRY_MACRO
} mcsh_entry_type;

struct mcsh_entry_s
{
  uint64_t id;
  mcsh_entry_type type;
  mcsh_stack* stack;
  mcsh_entry* parent;
  int64_t depth;
  strmap vars;
  int shift;
  // Pointer because this may be an alias
  list_array* args;
  // Only used if this is an ENTRY_MODULE:
  mcsh_module* module;
};

bool mcsh_code_name(mcsh_code type, char* output);

struct mcsh_exception_s
{
  char* tag;
  mcsh_exception* cause;
  char* text;

  // Source:
  char* source;
  int   line;
};

typedef struct
{
  pid_t pid;
  mcsh_vm** vms;
  /// Capacity of vms:
  size_t vm_capacity;
  /// Number of running VMs:
  size_t vm_count;
  mcsh_parse_state parse_state;
  struct table* builtins;
  struct table* exprs;
  mcsh_logger logger;
} mcsh_system;

extern mcsh_system mcsh;

typedef enum
{
  MCSH_MODE_PROTO,
  MCSH_MODE_INTERACTIVE,
  MCSH_MODE_SCRIPT,
  MCSH_MODE_STRING
} mcsh_mode;

typedef struct
{
  char mcsh_command[128];
  FILE* stream;
  mcsh_mode mode;
  unsigned int argc;
  /**
     If MODE_INTERACTIVE: unused
     If MODE_STRING:
     argv contains each -c argument
     If MODE_SCRIPT:
     argv[0] is the name of the script (or "stdin")
     The rest are arguments to the script
  */
  char** argv;
  strmap globals;
} mcsh_cmd_line;

#include "mcsh-data.h"

#if 0
/** Ensure value is of type or crash with message about context */
static inline void
mcsh_type_assert(mcsh_value* value, int type, const char* context)
{
  if (value->type != type)
  {
    char type_wanted[64];
    char type_given [64];
    mcsh_value_type_name(value->type, type_given);
    mcsh_value_type_name(type,        type_wanted);
    valgrind_assert_failed_msg("type assertion failed in %s\n"
                               "     wanted: %s given: %s",
                               context, type_wanted, type_given);
  }
}
#endif

bool mcsh_init(void);

void mcsh_status_init(mcsh_status* status);

void mcsh_cmd_line_init(mcsh_cmd_line* cmd);

/**
   Handle the options to mcsh.
   Caller must own error string, size 1024.
*/
bool mcsh_parse_options(unsigned int argc, char* argv[],
                        mcsh_cmd_line* cmd, char* error);

/**
   Handle the arguments to the user script.
   Caller must own error string, size 1024.
*/
bool mcsh_parse_args(unsigned int argc, char* argv[],
                     mcsh_cmd_line* cmd, char* error);

void mcsh_handle_cmd_string(list_array* cmd_tmp,
                            mcsh_cmd_line* cmd);

void mcsh_cmd_line_finalize(mcsh_cmd_line* cmd);

void mcsh_vm_init(mcsh_vm* vm);

void mcsh_vm_init_argv(mcsh_vm* vm, int argc, char** argv);

void mcsh_vm_init_cmd(mcsh_vm* vm, mcsh_cmd_line* cmd);

void mcsh_module_init(mcsh_module* module, mcsh_vm* vm);

void mcsh_stack_init(mcsh_stack* stack, mcsh_vm* vm);

static inline mcsh_vm*
mcsh_entry_vm(mcsh_entry* entry)
{
  return entry->stack->vm;
}

bool mcsh_stack_search(mcsh_logger* logger,
                       mcsh_entry* entry, const char* name,
                       mcsh_value** result);

void mcsh_entry_init_module(mcsh_entry* entry,
                            mcsh_module* module,
                            mcsh_entry* parent);

/** The positional arguments seen from entry, as used by $0, $1, $@,
    $* and shift.  Element 0 is the function or script name; the rest
    are the positional arguments.  They belong to the nearest function
    frame or module: an inplace or macro call shares its caller's.  At
    module level the list is built on first use from the vm's argv.
    owner (may be NULL) receives that frame or module entry, whose
    shift counter says how many arguments have been shifted off.
    Returns NULL if there are no arguments. */
list_array* mcsh_args(mcsh_entry* entry, mcsh_entry** owner);

/** The module entry that entry runs in (its nearest module ancestor) */
mcsh_entry* mcsh_entry_module(mcsh_entry* entry);

/** A new list value holding P's extra arguments: the value of a
    rest parameter NAME... */
mcsh_value* mcsh_rest_list(mcsh_vm* vm, mcsh_parameters* P);

bool mcsh_module_parse(const char* source,
                       const char* name,
                       char* code,
                       mcsh_module* module);

void mcsh_module_print(mcsh_module* module, int indent);

/** Log a new line of code */
void mcsh_log_line(mcsh_module* module, const char* code);

bool mcsh_import(mcsh_module* caller, const char* name,
                 mcsh_value** output, mcsh_status* status);

bool mcsh_source(mcsh_module* caller, const char* name,
                 mcsh_value** output, mcsh_status* status);

bool mcsh_eval(mcsh_module* caller, char* code,
               mcsh_value** output, mcsh_status* status);

/** The interactive prompt the user defined: if a function prompt
    exists, run it and set *prompt to its result (the caller frees
    it).  Otherwise, or if it fails, set *prompt to NULL. */
bool mcsh_user_prompt(mcsh_module* module, char** prompt,
                      mcsh_status* status);

/** Run ~/.config/mcsh/start.mc in the VM's main module, if it exists.
    Called once when a VM starts. */
bool mcsh_run_start_file(mcsh_vm* vm);

void mcsh_stmt_print(mcsh_stmt* stmt, int indent);

void mcsh_value_free(mcsh_logger* logger, mcsh_value* value);

void mcsh_value_drop(mcsh_logger* logger, mcsh_value* value);

void mcsh_thing_show(mcsh_thing* thing, int indent);

mcsh_thing* mcsh_thing_token_new_value(mcsh_module* module,
                                       mcsh_value* value);

void mcsh_block_print(mcsh_block* block, int indent);

void mcsh_subcmd_print(mcsh_subcmd* subst, int indent);

void mcsh_subfun_print(mcsh_subfun* subst, int indent);

void mcsh_token_print(mcsh_token* token);

/* void mcsh_stmt_end2(void); */

void mcsh_block_start(void);

void mcsh_block_end2(void);

void mcsh_subcmd_start(void);

void mcsh_subfun_start(void);

bool mcsh_raise(mcsh_status* status, const char* source, int line,
                const char* tag, const char* fmt, ...);

/** Use when line/source are unknown */
bool mcsh_raise0(mcsh_status* status,
                 const char* tag, const char* fmt, ...);

void mcsh_exception_free(mcsh_exception* exception);

void mcsh_exception_reset(mcsh_status* status);

void mcsh_module_end(void);

/** HP: Hypertext Processing */
void mcsh_hp(mcsh_vm* vm, const char* text, mcsh_status* status);

static inline void
mcsh_value_init(mcsh_value* value)
{
  // TODO: Move type assignment in here for compactness
  //       Short job when have clean SVN for testing
  value->refs       = 0;
  value->word_split = false;
  value->quoted     = false;
}

static inline void
mcsh_value_init_null(mcsh_value* value)
{
  mcsh_value_init(value);
  value->type = MCSH_VALUE_NULL;
  value->link = &mcsh_null;
}

static inline void
mcsh_value_init_string(mcsh_value* value, char* string)
{
  mcsh_value_init(value);
  value->type = MCSH_VALUE_STRING;
  value->string = string;
}

static inline void
mcsh_value_init_int(mcsh_value* value, int64_t i)
{
  mcsh_value_init(value);
  value->type    = MCSH_VALUE_INT;
  value->integer = i;
}

static inline void
mcsh_value_init_bool(mcsh_value* value, bool b)
{
  mcsh_value_init(value);
  value->type    = MCSH_VALUE_BOOL;
  // Stored in the integer slot: true=1, false=0.
  value->integer = b ? 1 : 0;
}

static inline void
mcsh_value_init_float(mcsh_value* value, double number)
{
  mcsh_value_init(value);
  value->type   = MCSH_VALUE_FLOAT;
  value->number = number;
}

static inline void
mcsh_value_init_list_sized(mcsh_value* value, size_t size)
{
  mcsh_value_init(value);
  value->type = MCSH_VALUE_LIST;
  value->list = list_array_construct(size);
}

static inline void
mcsh_value_init_list(mcsh_value* value)
{
  mcsh_value_init_list_sized(value, 4);
}

static inline void
mcsh_value_init_table(mcsh_value* value, size_t size)
{
  mcsh_value_init(value);
  value->type  = MCSH_VALUE_TABLE;
  value->table = table_create(size);
}

static inline void
mcsh_value_init_module(mcsh_value* value, mcsh_module* module)
{
  mcsh_value_init(value);
  value->type   = MCSH_VALUE_MODULE;
  value->module = module;
}

mcsh_value* mcsh_value_new_null(void);
mcsh_value* mcsh_value_new_link(mcsh_value* value);
mcsh_value* mcsh_value_new_int(int64_t i);
mcsh_value* mcsh_value_new_bool(bool b);
mcsh_value* mcsh_value_new_float(double f);
mcsh_value* mcsh_value_new_string(const char* s);
mcsh_value* mcsh_value_new_stringv(const char* fmt, ...);
mcsh_value* mcsh_value_new_string_null(void);
mcsh_value* mcsh_value_new_list(mcsh_vm* vm);
mcsh_value* mcsh_value_new_list_sized(mcsh_vm* vm, size_t size);
mcsh_value* mcsh_value_new_table(mcsh_vm* vm, size_t size);
mcsh_value* mcsh_value_new_module(mcsh_vm* vm,
                                  mcsh_module* module);
mcsh_value* mcsh_value_new_function(mcsh_module* module,
                                    mcsh_fn_type type,
                                    const char* name,
                                    mcsh_block* arglist,
                                    mcsh_block* code,
                                    mcsh_status* status);

mcsh_value* mcsh_value_new_activation(mcsh_activation* activation);

mcsh_value* mcsh_value_clone(mcsh_value* value);

static inline mcsh_value*
mcsh_value_new_from_int(int64_t i)
{
  return mcsh_value_new_int(i);
}

static inline mcsh_value*
mcsh_value_new_from_float(double f)
{
  return mcsh_value_new_float(f);
}

/** mcsh_value_new(v): a new mcsh_value holding v, chosen by v's C
    type: int, long, long long -> int; float, double -> float;
    char* or const char* -> string (copied). */
#define mcsh_value_new(v) _Generic((v),        \
    int:         mcsh_value_new_from_int,      \
    long:        mcsh_value_new_from_int,      \
    long long:   mcsh_value_new_from_int,      \
    float:       mcsh_value_new_from_float,    \
    double:      mcsh_value_new_from_float,    \
    char*:       mcsh_value_new_string,        \
    const char*: mcsh_value_new_string         \
  )((v))

/** See also mcsh_to_string() */
void mcsh_value_debug(mcsh_value* value);

void mcsh_value_assign(mcsh_value* target, mcsh_value* value);

int mcsh_table_size(mcsh_value* table);

void mcsh_table_add(mcsh_logger* logger,
                    mcsh_value* table,
                    mcsh_value* key, mcsh_value* value);

/** True if name is a keyword (e.g. if, loop, foreach) */
bool mcsh_is_keyword(const char* name);

bool mcsh_module_execute(mcsh_module* module,
                         mcsh_value** output,
                         mcsh_status* status);

bool mcsh_stmts_execute(mcsh_module* module, mcsh_stmts* stmts,
                        mcsh_value** output, mcsh_status* status);


/** Parser insertion point */
bool mcsh_module_put_token(mcsh_module* module, char* token);

/** Parser insertion point */
bool mcsh_module_end_stmt(mcsh_module* module, char* token);

bool mcsh_expr_scan(char* code, mcsh_node** node, mcsh_status* status);

void mcsh_node_to_expr(mcsh_node* node, mcsh_expr** output);

void mcsh_expr_print(mcsh_expr* expr, int indent);

bool mcsh_expr_eval(mcsh_vm* vm, mcsh_expr* expr, mcsh_value** output,
                    mcsh_status* status);

void mcsh_expr_finalize(mcsh_expr* expr);

void mcsh_entry_free(mcsh_entry* entry);

void mcsh_module_finalize(mcsh_module* module);

void mcsh_vm_stop(mcsh_vm* vm);

void mcsh_node_free(mcsh_node* node, int lvl);

/** Final stop to handle exceptions and errors
    This function cannot return an error,
    there are no more error handlers!
    status IN, exit_status OUT
 */
void mcsh_final_status(bool result, mcsh_status* status,
                       int* exit_status);

void mcsh_finalize(void);
