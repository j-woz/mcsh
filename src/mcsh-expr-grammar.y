
/**
  MCSH EXPR GRAMMAR Y
*/

%{
  #include <assert.h>
  #include <ctype.h>
  #include <stdio.h>
  #include <stdlib.h>

  #include "mcsh-expr-parser.h"

  // Declare stuff from Flex that Bison needs to know about:
  extern int mcsh_expr_lex();

  extern FILE* mcsh_expr_in;
  extern int   mcsh_expr_line;

  void yyerror(const char* message);

  /* True if s is a bare name: a letter or _, then letters, digits or _.
     Used by the assign rule to reject targets such as 3 or "s".  The
     check is made here, while parsing, so the error is reported as a
     syntax error with the rest of the parse.  The alternative is to
     check at evaluation (eval_binary, MCSH_OP_ASSIGN): then 3 = 4 would
     parse and fail only when run, with a different error.  The test
     0406-assign-err-3 expects the message text below, so change both
     if the check moves.  */
  static int expr_is_name(const char* s)
  {
    if (! (isalpha((unsigned char) s[0]) || s[0] == '_')) return 0;
    for (const char* p = s; *p; p++)
      if (! (isalnum((unsigned char) *p) || *p == '_')) return 0;
    return 1;
  }
%}

%define api.prefix {mcsh_expr_}
/* %define api.value.type {double} */
%define parse.error verbose


// Bison fundamentally works by asking flex to get the next token, which it
// returns as an object of type "yystype".  Initially (by default), yystype
// is merely a typedef of "int", but for non-trivial projects, tokens could
// be of any arbitrary data type.  So, to deal with that, the idea is to
// override yystype's default typedef to be a C union instead.  Unions can
// hold all of the types of tokens that Flex could return, and this this means
// we can return ints or floats or strings cleanly.  Bison implements this
// mechanism with the %union directive:
%union {
  char* sval;
  mcsh_node* node;
}

%token LPAREN
%token RPAREN
%token COMMA
%token ASSIGN
%token NL
%token END
%token SEMICOLON
%token <sval> EQ
%token <sval> NE
%token <sval> LT
%token <sval> GT
%token <sval> LE
%token <sval> GE
%token <sval> TOKEN
%token <sval> PLUS
%token <sval> MINUS
%token <sval> MULT
%token <sval> DIV
%token <sval> IDIV
%token <sval> MOD
%token <sval> QM
%token <sval> COLON
%token <sval> AND
%token <sval> OR
%token <sval> BANG
%token <sval> BXOR
%token <sval> POW

%type <node> program lines nonempty_line expr expr_seq assign arglist arg_items ;

%right ASSIGN
%left OR
%left AND
%left BXOR
%left EQ NE LT GT LE GE
%left PLUS MINUS
%left MULT DIV IDIV MOD
%right UMINUS BANG
%right POW

%start program

%%

program: lines END {
  // printf("parser: program END.\n");
  mcsh_parse_output_set($1);
  return 1;
 }

lines: %empty {
  $$ = NULL;
 }
        |
                lines nonempty_line
                {
                  $$ = mcsh_node_expr_join($1, $2, mcsh_expr_line);
                }
                ;
        |
                lines NL
                {
                  $$ = $1;
                }
                ;

/* A line that is not empty: an empty line must consume its NL (in
   lines NL), or the parser can reduce forever on a syntax error. */
nonempty_line:
                expr_seq
        |
                nonempty_line SEMICOLON expr_seq
                {
                  $$ = mcsh_node_expr_join($1, $3, mcsh_expr_line);
                }
                ;

/* The comma operator, as in C: lowest precedence, left to right; the
   value is the last operand.  It is kept out of expr so that a comma
   in a function call's argument list still separates arguments. */
expr_seq:
                assign
        |
                expr_seq COMMA assign
                {
                  $$ = mcsh_node_op(MCSH_OP_COMMA, $1, $3,
                                    mcsh_expr_line);
                }
                ;

/* Assignment, as in C: the target is a bare name and the result is the
   value.  Only here, not inside operators, so 1 + x = 3 is an error. */
assign:
                TOKEN ASSIGN assign
                {
                  // Parse-time check (see expr_is_name).  yyerror() marks the
                  // parse as failed; the node is still built, and
                  // mcsh_expr_scan() then reports the error.
                  if (! expr_is_name($1))
                    yyerror("syntax error: assignment target must be a name");
                  $$ = mcsh_node_op(MCSH_OP_ASSIGN,
                                    mcsh_expr_node_token($1, mcsh_expr_line),
                                    $3, mcsh_expr_line);
                }
        |
                expr
                ;

expr:
                TOKEN
                {
                  $$ = mcsh_expr_node_token($1, mcsh_expr_line);
                }
        |
                TOKEN LPAREN arglist RPAREN
                {
                  $$ = mcsh_node_call($1, $3, mcsh_expr_line);
                }
        |
                LPAREN expr_seq RPAREN
                {
                  $$ = $2;
                  // printf("unpack parens\n");
                }
        |
                expr QM expr COLON expr
                {
                  // printf("found TERN\n");
                  $$ = mcsh_node_tern($1, $3, $5, mcsh_expr_line);
                }
        |
                expr EQ expr
                {
                  // printf("found: EQ: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_EQ, $1, $3,
                                    mcsh_expr_line);
                }
        |
                expr NE expr
                {
                  // printf("found: NE: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_NE, $1, $3, mcsh_expr_line);
                }
        |
                expr LT expr
                {
                  // printf("found: LT: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_LT, $1, $3,
                                    mcsh_expr_line);
                }
        |
                expr GT expr
                {
                  // printf("found: GT: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_GT, $1, $3,
                                    mcsh_expr_line);
                }
        |
                expr LE expr
                {
                  $$ = mcsh_node_op(MCSH_OP_LE, $1, $3,
                                    mcsh_expr_line);
                }
        |
                expr GE expr
                {
                  $$ = mcsh_node_op(MCSH_OP_GE, $1, $3,
                                    mcsh_expr_line);
                }
        |
                expr AND expr
                {
                  // printf("found: AND: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_AND, $1, $3,
                                    mcsh_expr_line);
                }
        |
                expr OR expr
                {
                  // printf("found: OR: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_OR, $1, $3,
                                    mcsh_expr_line);
                }
        |
                BANG expr
                {
                  $$ = mcsh_node_op(MCSH_OP_NOT, $2, NULL,
                                    mcsh_expr_line);
                }
        |
                MINUS expr %prec UMINUS
                {
                  $$ = mcsh_node_op(MCSH_OP_NEG, $2, NULL,
                                    mcsh_expr_line);
                }
        |
                expr PLUS expr
                {
                  // printf("found: PLUS: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_PLUS, $1, $3,
                                    mcsh_expr_line);
                }
        |
                expr MINUS expr
                {
                  // printf("found: minus: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_MINUS, $1, $3,
                                    mcsh_expr_line);
                }
        |
                expr MULT expr
                {
                  // printf("found: mult: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_MULT, $1, $3,
                                    mcsh_expr_line);
                }
        |       expr POW expr
                {
                  $$ = mcsh_node_op(MCSH_OP_POW, $1, $3,
                                    mcsh_expr_line);
                }
        |       expr BXOR expr
                {
                  $$ = mcsh_node_op(MCSH_OP_BXOR, $1, $3,
                                    mcsh_expr_line);
                }
        |       expr DIV expr
                {
                  // printf("found: div: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_DIV, $1, $3,
                                    mcsh_expr_line);
                }
        |       expr IDIV expr
                {
                  // printf("found: idiv: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_IDIV, $1, $3,
                                    mcsh_expr_line);
                }
        |       expr MOD expr
                {
                  // printf("found: mod: %s\n", $2);
                  $$ = mcsh_node_op(MCSH_OP_MOD, $1, $3,
                                    mcsh_expr_line);
                }
        ;

arglist:
                %empty
                {
                  $$ = mcsh_node_args_new(mcsh_expr_line);
                }
        |
                arg_items
                {
                  $$ = $1;
                }
                ;

arg_items:
                expr
                {
                  $$ = mcsh_node_args_add(
                         mcsh_node_args_new(mcsh_expr_line), $1);
                }
        |
                arg_items COMMA expr
                {
                  $$ = mcsh_node_args_add($1, $3);
                }
                ;

%%

/* line: */
/*                 expr ; */


        /* | */
        /*         line SEMICOLON expr { */

        /*         } */
        /*         ; */


// extern int yylex(void);

void
yyerror(const char* message)
{
  mcsh_expr_grammar_status = false;

  // printf("MCSH EXPR ERROR: line=%i %s \n", mcsh_expr_line, s);

  valgrind_assert(mcsh_expr_grammar_message == NULL);

  mcsh_expr_grammar_message = strdup(message);

  // exit(EXIT_FAILURE);
}
