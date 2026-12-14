#define _POSIX_C_SOURCE 200809L

#include<stdio.h>
#include<stdlib.h>
#include<string.h>
#include<sys/types.h>

#include<unistd.h>
#include<sys/wait.h>
#include<fcntl.h>
#include<limits.h>

#include<signal.h>
#include<errno.h>

static int is_blank(const char *str)
{
    while(*str!='\0')
    {
        if(*str!=' '&&*str!='\t'&&*str!='\n'&&*str!='\r')
        {
            return 0;
        }
        str++;
    }

    return 1;
}

//负责解析一条命令
typedef struct
{
    char *argv[64];
    int argc;

    char *input_file;
    char *output_file;

    int append;
}Command;

//负责解析由多条命令组成的管道
typedef struct 
{
    Command commands[64];
    int command_count;

    int background;
    
}Pipeline;

static char previous_dir[4096]="";

//函数声明
static void wait_for_child(pid_t pid);
static void reset_child_sigint(void);

static char operator_token[3];
static int pending_operator=0;

static char *next_token(char **cursor)
{
    char *p=*cursor;

    //如果上一次扫描普通参数时，遇到了重定向符号
    if(pending_operator)
    {
        pending_operator=0;
        return operator_token;
    }

    //跳过空格和Tab
    while(*p==' '||*p=='\t')
    {
        p++;
    }

    if(*p=='\0')
    {
        *cursor=p;
        return NULL;
    }

    //直接识别位于当前位置的重定向符号
    if(*p=='<'||*p=='>')
    {
        operator_token[0]=*p;
        operator_token[1]='\0';
        p++;

        if(operator_token[0]=='>'&&*p=='>')
        {
            operator_token[1]='>';
            operator_token[2]='\0';
            p++;
        }

        *cursor=p;
        return operator_token;
    }

    //读取普通参数
    char *token=p;

    while(*p!='\0'&&*p!=' '&&*p!='\t'&&*p!='<'&&*p!='>')
    {
        p++;
    }

    //如果遇到重定向符号，先保存它
    if(*p=='<'||*p=='>')
    {
        operator_token[0]=*p;
        operator_token[1]='\0';
        p++;

        if(operator_token[0]=='>'&&*p=='>')
        {
            operator_token[1]='>';
            operator_token[2]='\0';
            p++;
        }

        pending_operator=1;
    }

    //结束当前普通参数
    if(p!=token)
    {
        char *end=token;

        while(*end!='\0'&&*end!=' '&&*end!='\t'&&*end!='<'&&*end!='>')
        {
            end++;
        }

        if(*end!='\0')
        {
            if(*end==' '||*end=='\t')
            {
                *end='\0';
                p++;
            }
            else
            {
                *end='\0';
            }
        }
    }

    *cursor=p;
    return token;
}

static int parse_command(char *line,Command *cmd)
{
    memset(cmd,0,sizeof(Command));
    pending_operator=0;

    char *cursor=line;
    char *token=next_token(&cursor);

    while(token!=NULL)
    {
        if(strcmp(token,"<")==0)
        {
            token=next_token(&cursor);

            if(token==NULL)
            {
                fprintf(stderr,"语法错误：<后缺少文件名\n");
                return -1;
            }

            if(strcmp(token,"<")==0||strcmp(token,">")==0||strcmp(token,">>")==0)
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

        else if(strcmp(token,">>")==0)
        {
            token=next_token(&cursor);

            if(token==NULL)
            {
                fprintf(stderr,"语法错误:>>后缺少文件名\n");
                return -1;
            }

            if(strcmp(token,"<")==0||strcmp(token,">")==0||strcmp(token,">>")==0)
            {
                fprintf(stderr,"语法错误：>>后缺少文件名\n");
                return -1;
            }

            if(cmd->output_file!=NULL)
            {
                fprintf(stderr,"重复的输出重定向\n");
                return -1;
            }

            cmd->output_file=token;
            cmd->append=1;
        }

        else if(strcmp(token,">")==0)
        {
            token=next_token(&cursor);

            if(token==NULL)
            {
                fprintf(stderr,"语法错误:>后缺少文件名\n");
                return -1;
            }

            if(strcmp(token,"<")==0 || strcmp(token,">")==0||strcmp(token,">>")==0)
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

        token=next_token(&cursor);
    }

    cmd->argv[cmd->argc]=NULL;

    if(cmd->argc==0)
    {
        fprintf(stderr,"语法错误：缺少命令\n");
        return -1;
    }
    return 0;
}

static int parse_pipeline(char *line,Pipeline *pipeline)
{
    memset(pipeline,0,sizeof(Pipeline));

    size_t len=strlen(line);

    //删除最后的空格或者治表符
    while(len>0&&(line[len-1]==' '||line[len-1]=='\t'))
    {
        line[--len]='\0';
    }

    //接下来最后一个符号如果是&

    for(size_t i=0;i<len;i++)
    {
        if(line[i]=='&'&&i!=len-1)
        {
            fprintf(stderr,"语法错误：&只能出现在命令末尾\n");
            return -1;
        }
    }

    if(len>0&&line[len-1]=='&')
    {
        //先把这个信息记录下来
        pipeline->background=1;

        //因为&不是普通参数，所以记录下来之后就要把它删掉
        line[--len]='\0';

        while(len>0&&(line[len-1]==' '||line[len-1]=='\t'))
        {
            line[--len]='\0';
        }
    }
    char *start=line;  //指向当前待解析命令的起始位置
    char *pipe_pos=NULL;  //用于记录找到|的位置

    //准备逐个处理管道符
    while((pipe_pos=strchr(start,'|'))!=NULL)
    {
        if(pipeline->command_count>=63)
        {
            fprintf(stderr,"管道命令数量过多\n");
            return -1;
        }

        if(is_blank(start))
        {
            fprintf(stderr,"语法错误：管道符左边缺少命令\n");
            return -1;
        }

        *pipe_pos='\0';  //把管道符替换成'\0',这样原来的一整行就被切断了
 
        if(parse_command(start,&pipeline->commands[pipeline->command_count])==-1)
        return -1;

        pipeline->command_count++;
        start=pipe_pos+1;  //把解析起点移到下一条命令
    }

    //检查最后一条命令是否为空
    if(is_blank(start))
    {
        fprintf(stderr,"语法错误：管道符后缺少命令\n");
        return -1;
    }

    //解析最后一条命令
    if(pipeline->command_count>=64)
    {
        fprintf(stderr,"管道命令数量过多\n");
        return -1;
    }

    if(parse_command(start,&pipeline->commands[pipeline->command_count])==-1)
    return -1;

    pipeline->command_count++;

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
    if(cmd->argc==2 && strcmp(cmd->argv[1],"-")==0)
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
static void execute_command(Command *cmd,int background)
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
        reset_child_sigint();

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
            int flags=O_WRONLY|O_CREAT;

            if(cmd->append)
            {
                flags|=O_APPEND;//写入时追加到文件末尾
            }
            else
            {
                flags|=O_TRUNC;//打开文件时清空原有内容
            }

            int fd=open(cmd->output_file,flags,0644);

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
        if(background)
        {
            printf("[后台进程 PID: %d]\n",pid);
        }
        else
        {
            //前台命令：等待子进程结束
            wait_for_child(pid);
        }
    }
}

static void execute_pipeline(Pipeline *pipeline)
{
    int count=pipeline->command_count;

    if(count<2||count>64)
    {
        fprintf(stderr,"管道命令数量不合法\n");
        return;
    }

    int pipes[63][2];

    pid_t pids[64];

    for(int i=0;i<count-1;i++)
    {
        if(pipe(pipes[i])==-1)
        {
            perror("pipe");

            for(int j=0;j<i;j++)
            {
                close(pipes[j][0]);
                close(pipes[j][1]);
            }
            return;
        }
    }
    int started=0;

    for(int i=0;i<count;i++)
    {
        pid_t pid=fork();

        if(pid==-1)
        {
            perror("fork");
            break;
        }

        if(pid==0)
        {
            reset_child_sigint();

            if(i>0)
            {
                if(dup2(pipes[i-1][0],STDIN_FILENO)==-1)
                {
                    perror("dup2");
                    _exit(1);
                }
            }

            if(i<count-1)
            {
                if(dup2(pipes[i][1],STDOUT_FILENO)==-1)
                {
                    perror("dup2");
                    _exit(1);
                }
            }
            
            for(int j=0;j<count-1;j++)
            {
                close(pipes[j][0]);
                close(pipes[j][1]);
            }
            
            Command *cmd=&pipeline->commands[i];

            if(cmd->input_file!=NULL)
            {
                int fd=open(cmd->input_file,O_RDONLY);

                if(fd==-1)
                {
                    perror("open input");
                    _exit(1);
                }

                if(dup2(fd,STDIN_FILENO)==-1)
                {
                    perror("dup2 input");
                    close(fd);
                    _exit(1);
                }
                close(fd);
            }

            if(cmd->output_file!=NULL)
            {
                int flags=O_WRONLY|O_CREAT;

                if(cmd->append)
                flags|=O_APPEND;

                else
                flags|=O_TRUNC;

                int fd=open(cmd->output_file,flags,0644);

                if(fd==-1)
                {
                    perror("open output");
                    _exit(1);
                }

                if(dup2(fd,STDOUT_FILENO)==-1)
                {
                    perror("dup2 output");
                    close(fd);
                    _exit(1);
                }
                close(fd);
            }

            execvp(cmd->argv[0],cmd->argv);

            perror(cmd->argv[0]);
            _exit(127);
        }
        else
        {
            pids[started]=pid;
            started++;
        }
    }

    for(int i=0;i<count-1;i++)
    {
        close(pipes[i][0]);
        close(pipes[i][1]);
    }

    if(!pipeline->background)
    {
        for(int i=0;i<started;i++)
        {
            wait_for_child(pids[i]);
        }
    }
    else
    {
        printf("[后台管道已启动]\n");
    }
}

static void sigchld_handle(int signo)
{
    (void)signo;

    while(waitpid(-1,NULL,WNOHANG)>0)
    {
    }
}

//等待指定子进程结束
static void wait_for_child(pid_t pid)
{
    while(waitpid(pid,NULL,0)==-1)
    {
        if(errno==EINTR)
        {
            continue;
        }

        if(errno==ECHILD)
        {
            //子进程可能已经被SIGCHLD处理函数回收；
            return;
        }

        perror("waitpid");
        return;
    }
}

static void reset_child_sigint(void)
{
    struct sigaction sa;

    memset(&sa,0,sizeof(sa));
    sa.sa_handler=SIG_DFL;
    sigemptyset(&sa.sa_mask);

    if(sigaction(SIGINT,&sa,NULL)==-1)
    {
        perror("sigaction");
        _exit(1);
    }
}

int main()
{
    //注册SIGCHLD信号处理函数
    struct sigaction sa;
    memset(&sa,0,sizeof(sa));

    sa.sa_handler=sigchld_handle;  //指定子进程结束时调用哪个函数
    sigemptyset(&sa.sa_mask);
    sa.sa_flags=SA_RESTART|SA_NOCLDSTOP;

    if(sigaction(SIGCHLD,&sa,NULL)==-1)
    {
        perror("sigaction");
        return 1;
    }

    struct sigaction sa_int;
    memset(&sa_int,0,sizeof(sa_int));

    sa_int.sa_handler=SIG_IGN;
    sigemptyset(&sa_int.sa_mask);

    if(sigaction(SIGINT,&sa_int,NULL)==-1)
    {
        perror("sigaction");
        return 1;
    }

    char *line=NULL;//定义读命令的指针，一开始先初始化
    size_t capacity=0;//记录缓冲区容量

    while(1)
    {
        printf("myshell$ ");
        fflush(stdout);//确保该内容立即显示出来，不必等待输出缓冲区刷新

        ssize_t len=getline(&line,&capacity,stdin);//实际读取的字符数

        if(len==-1)
        {
            break;
        }
        line[strcspn(line,"\n")]='\0';

        if(is_blank(line))
        {
            continue;
        }

        if(strcmp(line,"exit")==0)
        {
            break;
        }
        
        Pipeline pipeline;

        if(parse_pipeline(line,&pipeline)==-1)
        {
            continue;
        }

        //单条命令时，检查是否为内置命令cd
        if(pipeline.command_count==1&&strcmp(pipeline.commands[0].argv[0],"cd")==0)
        {
            builtin_cd(&pipeline.commands[0]);
        }

        //只有一条普通命令
        else if(pipeline.command_count==1)
        {
            execute_command(&pipeline.commands[0],pipeline.background);
        }

        //多条命令，执行管道
        else
        {
            execute_pipeline(&pipeline);
        }
    }
    free(line);
    return 0;
}
