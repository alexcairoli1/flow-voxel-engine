#pragma once

// Windows: prints the exception, the faulting address and a symbolised stack
// to stderr when the program crashes, then ends it. Elsewhere does nothing.
void installCrashReporter();
