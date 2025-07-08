#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int main(int argc, char *argv[])
{
	if (argc == 1)// No argument.
	{
		const char *kErrorMessage = "sleep: Error! sleep must have argument.\n";
		write(1, kErrorMessage, strlen(kErrorMessage));
	}
	else if (argc > 2)
	{
		const char *kErrorMessage = "sleep: Error! Too many arguments.\n";
		write(1, kErrorMessage, strlen(kErrorMessage));
	}
	else
	{
		int sleep_time = atoi(argv[1]);
		sleep(sleep_time);
	}
	exit(0);
}
