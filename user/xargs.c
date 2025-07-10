#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/param.h"

#define MAX_LINE_LEN 512

int main(int argc, char *argv[]) {
    // If no command is provided to xargs.
    if (argc < 2) {
        fprintf(2, "usage: xargs <command> [initial-args...]\n");
        exit(1);
    }

    // Prepare the argument vector for the command to be executed.
    // We reserve space for the arguments from stdin and a NULL terminator.
    char *command_argv[MAXARG];
    int command_argc = 0;

    // Copy the command and initial arguments from argv.
    // We skip argv[0], which is "xargs".
    for (int i = 1; i < argc; i++) {
        command_argv[command_argc++] = argv[i];
    }

    char line_buf[MAX_LINE_LEN];
    char *p = line_buf;
    char c;

    // Read from standard input one character at a time.
    while (read(0, &c, 1) > 0) {
        if (c == '\n') {
            // Null-terminate the current line in the buffer.
            *p = '\0';

            // Append the line from stdin as a new argument.
            command_argv[command_argc] = line_buf;
            // The argument list must be null-terminated for exec.
            command_argv[command_argc + 1] = 0;

            // Fork a new process to execute the command.
            if (fork() == 0) {
                // This is the child process.
                exec(command_argv[0], command_argv);
                // exec only returns on error.
                fprintf(2, "xargs: exec %s failed\n", command_argv[0]);
                exit(1);
            } else {
                // This is the parent process. Wait for the child to finish.
                wait(0);
            }

            // Reset the buffer pointer for the next line.
            p = line_buf;
        } else {
            // Add the character to the line buffer.
            if (p < line_buf + sizeof(line_buf) - 1) {
                *p++ = c;
            }
        }
    }

    exit(0);
}
