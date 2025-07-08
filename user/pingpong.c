#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int main(int argc, char *argv[])
{
	int child_to_parent_pipe[2];
	int parent_to_child_pipe[2];
	char *buf[512];

	pipe(child_to_parent_pipe);
	pipe(parent_to_child_pipe);
	if (fork() == 0)// The child
	{
		close(0);
		close(parent_to_child_pipe[1]);
		close(child_to_parent_pipe[0]);

		int number;
		
		number = read(parent_to_child_pipe[0], buf, sizeof(buf));
		close(parent_to_child_pipe[0]);
		write(child_to_parent_pipe[1], buf, number);
		close(child_to_parent_pipe[1]);

		printf("%d: received ping\n", getpid());
	}
	else// Parent
	{
		close(0);
		close(child_to_parent_pipe[1]);
		close(parent_to_child_pipe[0]);
		
		write(parent_to_child_pipe[1], "I", 1);
		close(parent_to_child_pipe[1]);
		read(child_to_parent_pipe[0], buf, sizeof(buf));
		close(child_to_parent_pipe[0]);

		printf("%d: received pong\n", getpid());
	}
	exit(0);
}
