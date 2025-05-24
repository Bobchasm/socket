/******************************************************************************
 * echo_server.c                                                               *
 *                                                                             *
 * Description: This file contains the C source code for an echo server.  The  *
 *              server runs on a hard-coded port and simply write back anything*
 *              sent to it by connected clients.  It does not support          *
 *              conflag clients.                                            *
 *                                                                             *
 * Authors: Athula Balachandran <abalacha@cs.cmu.edu>,                         *
 *          Wolf Richter <wolf@cs.cmu.edu>                                     *
 *                                                                             *
 *******************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <signal.h>
#include <string.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>
#include <errno.h>
#include "parse.h"
#include <sys/select.h>

#define ECHO_PORT 9999
#define BUF_SIZE 16384    //缓冲区大小
#define MAX_HEADER_BYTE 16384     //最大请求头数量
#define MAX_CLIENTS 1024     //最大支持连接数

int sock = -1, client_sock = -1;
char buf[BUF_SIZE];
char problems[BUF_SIZE];

int exception = 200;     //用于记录状态码，方便日志输出
const int MAX_RESPINSEBODY_BYTE = 16384;     //最大响应字节数
char SERVER_NAME[20] = "liso/1.1";    //服务器名称

int close_socket(int sock)
{
    if (close(sock))
    {
        fprintf(stderr, "Failed closing socket.\n");
        return 1;
    }
    return 0;
}
void handle_signal(const int sig)
{
    if (sock != -1)
    {
        fprintf(stderr, "\nReceived signal %d. Closing socket.\n", sig);
        close_socket(sock);
    }
    exit(0);
}
void handle_sigpipe(const int sig)
{
    if (sock != -1)
    {
        return;
    }
    exit(0);
}

//分割多个请求
char **split_requests(const char *target, int *num)
{
    char **requests = NULL;
    int count = 0;
    const char *flag = target;

    while (1)
    {
        const char *found = strstr(flag, "\r\n\r\n");     //利用每个HTTP请求结束时都有一个空行分割

        if (found == NULL)
        {
            if (*flag != '\0')
            {
                size_t len = strlen(flag);
                char *request = (char *)malloc(len + 1);
                if (request == NULL)
                    exit(EXIT_FAILURE);

                memcpy(request, flag, len + 4);
                request[len + 4] = '\0';

                char **temp = (char **)realloc(requests, (count + 5) * sizeof(char *));
                if (temp == NULL)
                    exit(EXIT_FAILURE);

                requests = temp;
                requests[count++] = request;
            }
            break;
        }
        else
        {
            size_t len = found - flag;
            if (len > 0)
            {
                char *request = (char *)malloc(len + 1);
                if (request == NULL)
                    exit(EXIT_FAILURE);
                memcpy(request, flag, len + 4);
                request[len + 4] = '\0';

                char **temp = (char **)realloc(requests, (count + 5) * sizeof(char *));
                if (temp == NULL)
                    exit(EXIT_FAILURE);

                requests = temp;
                requests[count++] = request;
            }
            flag = found + 4;
        }
    }

    *num = count;
    return requests;
}

//日志记录
void log(char *problem,struct sockaddr_in cli_addr)
{
    time_t error_date;
    struct tm *error_now_info;
    char error_date_buf[35];
    time(&error_date);
    error_now_info = localtime(&error_date);
    strftime(error_date_buf, 80, "%a, %d %b %Y %H:%M:%S GMT", error_now_info);
    fprintf(stdout, "[%s] [core: error] [pid %d:tid %d] [client %s] %s\n", error_date_buf, getpid(), getgid(), inet_ntoa(cli_addr.sin_addr), problems);     //Apache标准
}

int main(int argc, char *argv[])
{
    /* register signal handler */
    /* process termination signals */
    signal(SIGTERM, handle_signal);
    signal(SIGINT, handle_signal);
    signal(SIGSEGV, handle_signal);
    signal(SIGABRT, handle_signal);
    signal(SIGQUIT, handle_signal);
    signal(SIGTSTP, handle_signal);
    signal(SIGFPE, handle_signal);
    signal(SIGHUP, handle_signal);
    /* normal I/O event */
    signal(SIGPIPE, handle_sigpipe);
    // ssize_t readret;
    socklen_t cli_size;
    struct sockaddr_in addr, cli_addr;

    int client_sock, max_sd, activity;
    int client_sockets[MAX_CLIENTS] = {0};     //存放已连接套接字
    fd_set readfds;    //等待套接字集合

    fprintf(stdout, "----- Echo Server -----\n");

    /* all networked programs must create a socket */
    if ((sock = socket(PF_INET, SOCK_STREAM, 0)) == -1)
    {
        fprintf(stderr, "Failed creating socket.\n");
        return EXIT_FAILURE;
    }
    /* set socket SO_REUSEADDR | SO_REUSEPORT */
    int opt = 1;
    if (setsockopt(sock, SOL_SOCKET, SO_REUSEADDR | SO_REUSEPORT, &opt, sizeof(opt)))
    {
        fprintf(stderr, "Failed setting socket options.\n");
        return EXIT_FAILURE;
    }

    addr.sin_family = AF_INET;
    addr.sin_port = htons(ECHO_PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    /* servers bind sockets to ports---notify the OS they accept connections */
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)))
    {
        close_socket(sock);
        fprintf(stderr, "Failed binding socket.\n");
        return EXIT_FAILURE;
    }

    if (listen(sock, 5))
    {
        close_socket(sock);
        fprintf(stderr, "Error listening on socket.\n");
        return EXIT_FAILURE;
    }

    fprintf(stdout, "Waiting for connections...\n");
    /* finally, loop waiting for input and then write it back */
    while (1)
    {
        //初始化等待套接字集合
        FD_ZERO(&readfds);    //清空
        FD_SET(sock, &readfds);    //将监听套接字加入集合
        max_sd = sock;

        //将所有已连接套接字加入集合
        for (int i = 0; i < MAX_CLIENTS; i++)
        {
            if (client_sockets[i] > 0)
            {
                FD_SET(client_sockets[i], &readfds);
                if (client_sockets[i] > max_sd)
                    max_sd = client_sockets[i];
            }
        }

        //等待请求
        activity = select(max_sd + 1, &readfds, NULL, NULL, NULL);

        if ((activity < 0) && (errno != EINTR))
        {
            fprintf(stderr, "Select error.\n");
        }

        //新客户端发来连接请求
        if (FD_ISSET(sock, &readfds))
        {
            cli_size = sizeof(cli_addr);
            if ((client_sock = accept(sock, (struct sockaddr *)&cli_addr, &cli_size)) < 0)   //建立已连接套接字
            {
                fprintf(stderr, "Accept error.\n");
                continue;
            }

            fprintf(stdout, "New connection from %s:%d in fd %d\r\n", inet_ntoa(cli_addr.sin_addr), ntohs(cli_addr.sin_port), client_sock);

            //寻找空闲存放位置
            for (int i = 0; i < MAX_CLIENTS; i++)
            {
                if (client_sockets[i] == 0)
                {
                    client_sockets[i] = client_sock;
                    break;
                }
            }
        }

        //依次处理发来请求的已连接套接字
        for (int i = 0; i < MAX_CLIENTS; i++)
        {
            //响应客户端发来的请求
            if (client_sockets[i] > 0 && FD_ISSET(client_sockets[i], &readfds))
            {
                memset(buf, 0, BUF_SIZE);     //清空缓冲区
                int readret = recv(client_sockets[i], buf, BUF_SIZE, 0);     //读取套接字中的请求内容

                //客户端已结束发送请求，关闭连接套接字
                if (readret == 0)
                {
                    getpeername(client_sockets[i], (struct sockaddr *)&cli_addr, &cli_size);
                    fprintf(stdout, "Closed connection from %s:%d in fd %d\r\n", inet_ntoa(cli_addr.sin_addr), ntohs(cli_addr.sin_port), client_sockets[i]);
                    close_socket(client_sockets[i]);
                    client_sockets[i] = 0;    //让出空位
                }
                //读取出错
                else if (readret < 0)
                {
                    log("Recv error",cli_addr);
                    close_socket(client_sockets[i]);
                    client_sockets[i] = 0;
                }
                else
                {
                    fprintf(stdout, "Received (total %d bytes):\r\n\r\n%s\r\n", readret, buf);

                    int requestAmount = 0;    //要处理的请求个数
                    char **store;    //存放分割后的请求
                    store = split_requests(buf, &requestAmount);

                    if (requestAmount == 0)
                        continue;

                    memset(buf, 0, sizeof(BUF_SIZE));    //清空缓冲区，准备响应内容

                    //依次处理每个请求
                    for (int j = 0; j < requestAmount; j++)
                    {
                        // fprintf(stdout, "i=%d\r\n", j);

                        char buffer[BUF_SIZE];    //临时响应内容缓冲区
                        memset(buffer, 0, sizeof(buffer));

                        //分割后的最后一个字符串可能不为请求，边界处理
                        if (!strcmp(store[j], "\r\n"))
                            continue;

                        //解析请求内容
                        Request *request = parse(store[j], strlen(store[j]), client_sockets[i]);

                        //解析失败，请求格式可能错误，响应400状态码
                        if (request == NULL)
                        {
                            strcat(buffer, "HTTP/1.1 400 Bad request\r\n\r\n");
                            strcat(buf, buffer);
                            log("Requset parse failed",cli_addr);
                            
                            continue;
                        }

                        //检查HTTP版本，除HTTP1.1不支持其他版本，响应505状态码
                        if (strcmp(request->http_version, "HTTP/1.1"))
                        {
                            strcat(buffer, "HTTP/1.1 505 HTTP Version not supported\r\n\r\n");
                            strcat(buf, buffer);
                            log("Don't support HTTP version",cli_addr);
                            continue;
                        }

                        //检查请求头数量，超过最大限制，响应400状态码
                        if (sizeof(request->headers) > MAX_HEADER_BYTE)
                        {
                            strcat(buffer, "HTTP/1.1 400 Bad request\r\n\r\n");
                            strcat(buf, buffer);
                            log("The requset headers are too large",cli_addr);
                            continue;
                        }

                        //分别处理不同的Method，做出不同响应
                        int isImplement = 1;     //用于最后判断方法是否实现
                        //GET, HEAD方法存在重合步骤，先放在一起处理，后分情况
                        if (!strcmp(request->http_method, "GET") || !strcmp(request->http_method, "HEAD"))
                        {
                            char url[100] = "./static_site/";     //静态资源存储根路径
                            if (!strcmp(request->http_uri, "/"))     //请求index.html文件时可能省略路径文件名为 '/'
                                strcat(url, "index.html");     //补全文件路径
                            else     //其他情况直接使用路径
                                strcat(url, request->http_uri);

                            struct stat stat_buf;    //文件元数据
                            if (stat(url, &stat_buf) == -1)    //文件操作错误处理
                            {
                                char problem[100];
                                switch (errno)
                                {
                                case ENOENT:
                                    strcat(problem, "File does not exist: ");
                                    strcat(problem, url);
                                    strcat(problem, ".\n");
                                    break;
                                case ENOTDIR:
                                    strcat(problem, "The dictory in the url isn't real.\n");
                                    break;
                                case ELOOP:
                                    strcat(problem, "There are too many symbol problems in wanted open file.\n");
                                    break;
                                case EFAULT:
                                    strcat(problem, "Invaild pointer.\n");
                                    break;
                                default:
                                    strcat(problem, "No matched errno.\n");
                                }
                                log(problem,cli_addr);

                                //文件打开失败，响应404状态码
                                strcat(buffer, "HTTP/1.1 404 Not Found\r\n\r\n");
                                strcat(buf, buffer);
                                continue;
                            }

                            //开始编辑响应的格式内容
                            strcat(buffer, "HTTP/1.1 200 OK");    //响应行
                            strcat(buffer, "\r\nServer: ");     //服务器名称
                            strcat(buffer, SERVER_NAME);

                            //编辑请求时间信息
                            strcat(buffer, "\r\nDate: ");
                            time_t now_date;
                            struct tm *now_info;
                            char date_buf[35];
                            time(&now_date);
                            now_info = localtime(&now_date);
                            strftime(date_buf, 80, "%a, %d %b %Y %H:%M:%S GMT", now_info);
                            strcat(buffer, date_buf);

                            //请求文件长度
                            strcat(buffer, "\r\nContent-Length: ");
                            char len_buf[10];
                            sprintf(len_buf, "%ld", stat_buf.st_size);
                            strcat(buffer, len_buf);

                            //请求文件类型
                            strcat(buffer, "\r\nContent-type: ");
                            char ext[10] = "";    //通过文件后缀名判断
                            int n = sizeof(url) / sizeof(url[0]);
                            int k;
                            for (k = n - 1; k >= 0; k--)
                            {
                                if (url[k] == '.')
                                    break;
                            }
                            strcpy(ext, url + k + 1);
                            char file_type[20];
                            memset(file_type, 0, sizeof(file_type));
                            if (!strcmp(ext, "html") || !strcmp(ext, "css"))
                                strcat(file_type, "text/");
                            else if (!strcmp(ext, "png") || !strcmp(ext, "jpeg") || !strcmp(ext, "gif"))
                                strcat(file_type, "image/");
                            strcat(file_type, ext);
                            strcat(buffer, file_type);

                            //文件最后修改时间
                            strcat(buffer, "\r\nLast-modified: ");
                            time_t modi_date = stat_buf.st_mtime;
                            struct tm *modi_info;
                            char modi_buf[35];
                            time(&modi_date);
                            modi_info = gmtime(&modi_date);
                            strftime(modi_buf, 80, "%a, %d %b %Y %H:%M:%S GMT", modi_info);
                            strcat(buffer, modi_buf);

                            strcat(buffer, "\r\nConnection: keep-alive\r\n\r\n");    //连接类型

                            //GET方法需要响应文件内容，HEAD不用，单独处理
                            if (!strcmp(request->http_method, "GET"))
                            {
                                char msg[MAX_RESPINSEBODY_BYTE];    //存放文件内容
                                memset(msg, 0, MAX_RESPINSEBODY_BYTE);
                                //打开文件
                                const int fd_in = open(url, O_RDONLY);
                                if (fd_in < 0)
                                {
                                    memset(buffer, 0, BUF_SIZE);
                                    strcat(buffer, "HTTP/1.1 404 Not Found\r\n\r\n");
                                    strcat(buf, buffer);

                                    log("Open file failed",cli_addr);
                                    continue;
                                }

                                //将文件内容读入缓冲区
                                int readRet = (int)read(fd_in, msg, BUFSIZ);
                                strcat(buffer, msg);
                                strcat(buffer, "\r\n\r\n");
                            }

                            strcat(buf, buffer);    //所有响应内容进入缓冲区

                            //成功响应日志记录，响应小于1字节单独处理
                            if (strlen(buf) < 1)
                                fprintf(stdout, "%s - - [%s] \"%s %s %s\" %d -\n", inet_ntoa(cli_addr.sin_addr), date_buf, request->http_method, request->http_uri, request->http_version, exception);
                            else
                                fprintf(stdout, "%s - - [%s] \"%s %s %s\" %d %d\n", inet_ntoa(cli_addr.sin_addr), date_buf, request->http_method, request->http_uri, request->http_version, exception, strlen(buf));
                        }

                        //POST方法
                        else if (!strcmp(request->http_method, "POST"))
                        {
                            //请求时间
                            time_t now_date;
                            struct tm *now_info;
                            char date_buf[35];
                            time(&now_date);
                            now_info = localtime(&now_date);
                            strftime(date_buf, 80, "%a, %d %b %Y %H:%M:%S GMT", now_info);
                            strcat(buf,store[j]);

                            if (strlen(buf) < 1000)
                                fprintf(stdout, "%s - - [%s] \"%s %s %s\" %d -\n", inet_ntoa(cli_addr.sin_addr), date_buf, request->http_method, request->http_uri, request->http_version, exception);
                            else
                                fprintf(stdout, "%s - - [%s] \"%s %s %s\" %d %d\n", inet_ntoa(cli_addr.sin_addr), date_buf, request->http_method, request->http_uri, request->http_version, exception, strlen(buf));
                        }
                        else
                            isImplement = 0;

                        //方法为实现，响应501状态码
                        if (!isImplement)
                        {
                            memset(buffer, 0, BUF_SIZE);
                            strcat(buffer, "HTTP/1.1 501 Not Implemented\r\n\r\n");
                            strcat(buf, buffer);
                        }

                        free(request);    //释放请求占用空间
                    }

                    //向客户端发送响应
                    if (send(client_sockets[i], buf, strlen(buf), 0) < 0)
                    {
                        fprintf(stdout, "Send back failed\r\n");
                        close_socket(client_sockets[i]);
                        client_sockets[i] = 0;
                    }
                }
            }
        }
    }

    close_socket(sock);
    return EXIT_SUCCESS;
}