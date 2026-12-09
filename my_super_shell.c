#include<stdio.h>
#include<stdlib.h>
#include<string.h>
#include<sys/types.h>

#include<unistd.h>
#include<sys/wait.h>
#include<fcntl.h>
#include<limits.h>

//保存命令
typedef struct
{
    char *argv[64];
    int argc;

    char *input_file;
    char *output_file;

    int append;
}Command;

//保存管道命令
typedef struct 
{
    Command commands[64];
    int command_count;

    int background;
    
}Pipeline;

static char previous_dir[4096]="";

static int parse_command(char *line,Command *cmd)
{
    memset(cmd,0,sizeof(Command));
    char *saveptr=NULL;
    
    char *token=strtok_r(line," \t", &saveptr);

    while(token!=NULL)
    {
        if(strcmp(token,"<")==0)
        {
            token=strtok_r(NULL," \t",&saveptr);

            if(token==NULL)
            {
                fprintf(stderr,"语法错误：<后缺少文件名\n");
                return -1;
            }

            if(strcmp(token,"<")==0||strcmp(token,">")==0)
            {
                fprintf(stderr,"语法错误:<后缺少文件名\n");
                return -1;
            }

            if(cmd->input_file!=NULL)
            {
                fprintf(stderr,"语法错误:重复输入重定向\n");
                return -1;
            }

            cmd->input_file=token;
        }

        else if(strcmp(token,">")==0)
        {
            token=strtok_r(NULL," \t",&saveptr);

            if(token==NULL)
            {
                fprintf(stderr,"语法错误:>后缺少文件名\n");
                return -1;
            }

            if(strcmp(token,"<")==0 || strcmp(token,">")==0)
            {
                fprintf(stderr,"语法错误：缺少输出文件名\n");
                return -1;
            }

            if(cmd->output_file!=NULL)
            {
                fprintf(stderr,"重复的输出重定向\n");
                return -1;
            }

            cmd->output_file=token;
        }

        else
        {
            if(cmd->argc>=63)
            {
                fprintf(stderr,"参数数量过多\n");
                return -1;
            }

            cmd->argv[cmd->argc]=token;
            cmd->argc++;
        }

        token=strtok_r(NULL," \t",&saveptr);
    }

    cmd->argv[cmd->argc]=NULL;

    if(cmd->argc==0)
    {
        fprintf(stderr,"语法错误：缺少命令\n");
        return -1;
    }
    return 0;
}

static void builtin_cd(Command *cmd)
{
    char current_dir[4096];
//获取当前工作目录
    if(getcwd(current_dir,sizeof(current_dir))==NULL)
    {
        perror("getcwd");
        return;
    }

    //处理cd-；
    if(cmd->argc>2 && strcmp(cmd->argv[1],"-")==0)
    {
        if(previous_dir[0]=='\0')
        {
            fprintf(stderr,"cd : OLDPWD not ste\n");
            return;
        }

        if(chdir(previous_dir)==-1)
        {
            perror("cd");
            return;
        }

        printf("%s\n",previous_dir);

        strcpy(previous_dir,current_dir);
        return;
    }

    //处理cd
    const char *target;
    if(cmd->argc<2)
    {
        target=getenv("HOME");

        if(target==NULL)
        {
            fprintf(stderr,"cd : HOME not set\n");
            return;
        }
    }

    else
    {
        target=cmd->argv[1];
    }

    if(chdir(target)==-1)
    {
        perror("cd");
        return;
    }

    strcpy(previous_dir,current_dir);

}

//创建子进程执行基础任务（ls，pwd等）
static void execute_command(Command *cmd)
{
    pid_t pid=fork();

    if(pid<0)//出错了
    {
        perror("fork");
        return;
    }

    //成功进入
    if(pid==0)
    {
        if(cmd->input_file!=NULL)
        {
            int fd=open(cmd->input_file,O_RDONLY);

            if(fd==-1)
            {
                perror(cmd->input_file);
                _exit(1);
            }

            if(fd!=STDIN_FILENO)
            {
                if(dup2(fd,STDIN_FILENO)==-1)
                {
                    perror("dup2");
                    close(fd);
                    _exit(1);
                }

                close(fd);
            }
        }

        if(cmd->output_file!=NULL)
        {
            int fd=open(cmd->output_file,O_WRONLY|O_CREAT|O_TRUNC,0644);

            if(fd==-1)
            {
                perror(cmd->output_file);
                _exit(1);
            }

            if(fd!=STDOUT_FILENO)
            {
                if(dup2(fd,STDOUT_FILENO)==-1)
                {
                    perror("dup2");
                    close(fd);
                    _exit(1);
                }
                close(fd);
            }
        }

        execvp(cmd->argv[0],cmd->argv);
        //如果没出错，不会执行下面这些东西
        perror(cmd->argv[0]);
        _exit(127);
    }

    else
    {
        //父进程：等待子进程结束
        waitpid(pid,NULL,0);
    }
}

int main()
{
    char *line=NULL;//定义读命令的指针，一开始先初始化
    size_t capacity=0;//记录缓冲区容量

    while(1)
    {
        printf("myshell$");
        fflush(stdout);//确保该内容立即显示出来，不必等待输出缓冲区刷新

        ssize_t len=getline(&line,&capacity,stdin);//实际读取的字符数

        if(len==-1)
        {
            break;
        }
        line[strcspn(line,"\n")]='\0';

        if(strcmp(line,"exit")==0)
        {
            break;
        }
        
        Command cmd;
        if(parse_command(line,&cmd)==-1)
        {
            continue;
        }
        if(cmd.argc==0)
        {
            continue;
        }

        if(strcmp(cmd.argv[0],"cd")==0)
        {
            builtin_cd(&cmd);
        }

        else
        {
            execute_command(&cmd);
        }
    }
    free(line);
    return 0;
}
