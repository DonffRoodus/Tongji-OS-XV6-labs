#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/fs.h"
#include "kernel/fcntl.h"

void GetLastName(char *res, char *path)
{
	char *p = path + strlen(path);
	for (; *p != '/'; --p);
	strcpy(res, p + 1);
}

void FindInThisDir(char *path, const char *kTargetName)
{
	//printf("DEBUG: Looking into dir %s\n", path);// DEBUG CODE
	int fd;
	struct stat st;
	if ((fd = open(path, O_RDONLY)) < 0)
	{
		fprintf(2, "find: cannot open %s\n", path);
		return;
	}

	if (fstat(fd, &st) < 0)
	{
		fprintf(2, "find: cannot stat %s\n", path);
		close(fd);
		return;
	}

	struct dirent de;
	char buf[512];
	char *p;
	if(strlen(path) + 1 + DIRSIZ + 1 > sizeof buf)
	{
     		printf("ls: path too long\n");
		return;
    	}
	strcpy(buf, path);
	p = buf + strlen(buf);
	*p++ = '/';
	while(read(fd, &de, sizeof(de)) == sizeof(de))
	{
		//printf("DEBUG: Testing %s\n", de.name);// DEBUG CODE
		if(de.inum == 0)
			continue;
		memmove(p, de.name, DIRSIZ);
		p[DIRSIZ] = 0;
		if(stat(buf, &st) < 0)
		{
			printf("ls: cannot stat %s\n", buf);
			continue;
		}
		char tmp[512];
		GetLastName(tmp, buf);
		if (st.type == T_DIR && !((tmp[0] =='.' && tmp[1] == 0) || (tmp[0] == '.' && tmp[1] == '.' && tmp[2] == 0)))
		{
			FindInThisDir(buf, kTargetName);
		}
		else if (st.type == T_FILE)
		{
			char tmp[512];
			GetLastName(tmp, buf);
			//printf("DEBUG: \nbuf--%s\ntemp--%s\n", tmp, kTargetName); //DEBUG CODE
			if (strcmp(tmp, kTargetName) == 0)
			{
				printf("%s\n", buf);
			}
		}
	}
	return;	
}

int main(int argc, char *argv[])
{
	if (argc != 3)
	{
		printf("find: Error! Invalid number of arguments\n");
	}

	FindInThisDir(argv[1], argv[2]);
	exit(0);
}
