/* Choose a reader before opening a file from a collaborator. */
#include <stdio.h>

#include "gamut/exchange.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    fputs("usage: exchange_identify FILE\n", stderr);
    return 2;
  }
  int reader;
  gamut_error err;
  if (gamut_exchange_identify(argv[1], &reader, &err)) {
    fprintf(stderr, "Cannot select a reader%s%s.\n", err.rule[0] ? " under rule " : "", err.rule);
    return 1;
  }

  switch (reader) {
    case GAMUT_EXCHANGE_V1_DATA:
      puts("gamut/1 data file. Use gamut_open.");
      break;
    case GAMUT_EXCHANGE_V1_MODEL:
      puts("gamut/1 model. Use gamut_open.");
      break;
    case GAMUT_EXCHANGE_STUDY:
      puts("gamut-draft/2 study or prediction. Use gamut_exchange_open.");
      break;
    case GAMUT_EXCHANGE_FIELD_MODEL:
      puts("gamut-draft/2 field model, the earlier one-field layout. Ask for a model contract.");
      break;
    case GAMUT_EXCHANGE_CONTRACT:
      puts("gamut-draft/2 model contract. Use gamut_exchange_open_contract.");
      break;
    default:
      fputs("This example does not recognize the reader.\n", stderr);
      return 1;
  }
  if (reader == GAMUT_EXCHANGE_V1_DATA || reader == GAMUT_EXCHANGE_V1_MODEL)
    puts("Contents unchecked.");
  else
    puts("Contents unchecked. Draft marking not shown.");
  return 0;
}
