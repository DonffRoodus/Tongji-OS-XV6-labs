#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

void primes(int p) __attribute__((noreturn));

int main(int argc, char *argv[])
{
	int p[2];
	pipe(p);

	if (fork() == 0)
	{
		close(p[1]);
		primes(p[0]);
	}
	else
	{
		close(p[0]);
		for (int i = 2; i <= 280; ++i)
		{
			write(p[1], &i, sizeof(i));
		}
		close(p[1]);

		wait(0);
	}
	exit(0);
}

void primes(int p)
{
	int prime;
	int is_more = read(p, &prime, sizeof(int));
	printf("prime %d\n", prime);
	if (is_more == 0)
	{
		close(p);
		exit(0);
	}

	int pipe_to_child[2];
	pipe(pipe_to_child);

	if (fork() == 0)
	{
		close(pipe_to_child[1]);
		close(p);
		primes(pipe_to_child[0]);
	}
	else
	{
		close(pipe_to_child[0]);
		int number;
		while(read(p, &number, sizeof(int)) > 0)
		{
			if (number % prime != 0)
			{
				write(pipe_to_child[1], &number, sizeof(int));
			}
		}

		close(pipe_to_child[1]);
		close(p);
		wait(0);
	}
	exit(0);
}
