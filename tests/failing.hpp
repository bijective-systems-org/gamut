// Allocations and writes that fail on purpose, for the tests of what a
// failure leaves behind. Linux only.
#ifndef GAMUT_TESTS_FAILING_HPP
#define GAMUT_TESTS_FAILING_HPP

// How many more allocations by `new`, or writes to a file by HDF5, go
// well before one fails. Below 0, none fails.
extern long g_failing_allocation, g_failing_write;
// Set when one has failed.
extern bool g_failed;

#endif  // GAMUT_TESTS_FAILING_HPP
