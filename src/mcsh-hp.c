
/**
   MCSH HP: Hypertext Processor
   Makes the program mchp
*/

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "buffer.h"
#include "mcsh.h"
#include "mcsh-preprocess.h"

int
main(int argc, char* argv[])
{
  setbuf(stdout, NULL);

  assert(argc > 0);
  assert(argv[0] != NULL);

  mcsh_init();
  mcsh_vm vm;
  mcsh_vm_init_argv(&vm, argc, argv);

  buffer code;
  buffer_init(&code, 1024);
  bool b = slurp_buffer(stdin, &code);
  assert(b);

  mcsh_script_preprocess(code.data);

  mcsh_status status;
  mcsh_status_init(&status);
  mcsh_hp(&vm, code.data, &status);
  // exit N in the code ends mchp with N; an uncaught exception gives 1
  int rc = EXIT_SUCCESS;
  if (status.code == MCSH_EXIT)
  {
    int64_t exit_code = EXIT_SUCCESS;
    if (status.value != NULL)
      mcsh_value_integer(status.value, &exit_code);
    rc = (int) exit_code;
  }
  else if (status.code == MCSH_EXCEPTION)
    rc = EXIT_FAILURE;

  buffer_finalize(&code);

  mcsh_finalize();
  return rc;
}
