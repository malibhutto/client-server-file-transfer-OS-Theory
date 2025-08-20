#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <semaphore.h>
#include <strings.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>

#define PORT 8080
#define MAX_CONCURRENT_CLIENTS 2

pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;
sem_t file_semaphore;

void* handleclient(void* arg);
int init_server_socket();
void accept_client_connection(int serverfd);
void handle_upload(int clientsock, char* filename);
void handle_download(int clientsock, char* filename);
void handle_screenshot(int clientsock);
void write_file_to_disk_sized(int clientsock, FILE* fp, unsigned long long total_bytes);
void send_file_to_client_sized(int clientsock, FILE* fp, unsigned long long total_bytes);
void send_reply_to_client(int clientsock, const char* message);
void shutdown_server(int serverfd);
void log_message(const char* message);
int authenticate(const char* username, const char* password);
int ensure_uploads_dir();
void sanitize_filename(const char* input, char* output, size_t out_size);
int recv_line(int sock, char* buf, size_t maxlen);
int send_line(int sock, const char* line);
ssize_t send_all(int sock, const void* buf, size_t len);
int recv_exact(int sock, void* buf, size_t len);

int main() {
    sem_init(&file_semaphore, 0, MAX_CONCURRENT_CLIENTS);
    int serverfd = init_server_socket();
    while (1) {
        accept_client_connection(serverfd);
    }
    shutdown_server(serverfd);
    sem_destroy(&file_semaphore);
    return 0;
}

int authenticate(const char* username, const char* password) {
    FILE* fp = fopen("users.txt", "r");
    if (!fp) {
        perror("User file open error");
        return 0;
    }

    char line[256];
    char stored_user[128];
    char stored_pass[128];

    while (fgets(line, sizeof(line), fp)) {
        if (sscanf(line, "%s %s", stored_user, stored_pass) == 2) {
            if (strcmp(username, stored_user) == 0 && strcmp(password, stored_pass) == 0) {
                fclose(fp);
                return 1;
            }
        }
    }

    fclose(fp);
    return 0;
}

int init_server_socket() {
    int serverfd;
    struct sockaddr_in server_addr;

    serverfd = socket(AF_INET, SOCK_STREAM, 0);
    if (serverfd < 0) {
        perror("Socket creation failed");
        exit(1);
    }

    int enable = 1;
    if (setsockopt(serverfd, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable)) < 0) {
        perror("setsockopt(SO_REUSEADDR) failed");
    }

    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(PORT);

    if (bind(serverfd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("Bind failed");
        exit(1);
    }

    if (listen(serverfd, 5) < 0) {
        perror("Listen failed");
        exit(1);
    }

    printf("Server started. To shut down the server, press Ctrl + C.\n");
    log_message("Server listening on port...");
    fflush(stdout);

    return serverfd;
}

void accept_client_connection(int serverfd) {
    struct sockaddr_in client_addr;
    socklen_t addr_size;
    addr_size = sizeof(client_addr);
    int* newsockfd = malloc(sizeof(int));
    *newsockfd = accept(serverfd, (struct sockaddr*)&client_addr, &addr_size);

    if (*newsockfd < 0) {
        perror("Accept failed");
        free(newsockfd);
        return;
    }

    log_message("Client connected. Creating thread...");

    pthread_t tid;
    if (pthread_create(&tid, NULL, handleclient, newsockfd) != 0) {
        perror("Thread creation failed");
        close(*newsockfd);
        free(newsockfd);
    } else {
        pthread_detach(tid);
    }
}

void* handleclient(void* arg) {
    int clientsock = *((int*)arg);
    free(arg);
    char buffer[1024] = {0};
    char username[128] = {0};
    char password[128] = {0};

    send_line(clientsock, "Enter username:");
    int bytes = recv_line(clientsock, username, sizeof(username));
    if (bytes <= 0) { close(clientsock); pthread_exit(NULL); }

    send_line(clientsock, "Enter password:");
    bytes = recv_line(clientsock, password, sizeof(password));
    if (bytes <= 0) { close(clientsock); pthread_exit(NULL); }

    if (!authenticate(username, password)) {
        send_line(clientsock, "Authentication failed. Goodbye.");
        close(clientsock);
        pthread_exit(NULL);
    }

    send_line(clientsock, "Authentication successful. Welcome!");
    printf("Client '%s' authenticated successfully.\n", username);

    while (1) {
        memset(buffer, 0, sizeof(buffer));
        int bytes = recv_line(clientsock, buffer, sizeof(buffer));
        if (bytes <= 0) {
            printf("Client disconnected (read error or closed).\n");
            break;
        }

        printf("Client: %s\n", buffer);

        if (strcmp(buffer, "exit") == 0) {
            printf("Client sent exit. Closing connection.\n");
            break;
        }

        if (strncasecmp(buffer, "upload ", 7) == 0) {
            char* filename = buffer + 7;
            handle_upload(clientsock, filename);
            continue;
        }

        if (strncasecmp(buffer, "download ", 9) == 0) {
            char* filename = buffer + 9;
            handle_download(clientsock, filename);
            continue;
        }

        if (strcmp(buffer, "screenshot") == 0) {
            handle_screenshot(clientsock);
            continue;
        }

        send_reply_to_client(clientsock, "Message received");
    }

    close(clientsock);
    pthread_exit(NULL);
}

void handle_upload(int clientsock, char* filename) {
    sem_wait(&file_semaphore);

    if (ensure_uploads_dir() != 0) {
        send_line(clientsock, "ERR cannot create uploads directory");
        sem_post(&file_semaphore);
        return;
    }

    char safe_name[256];
    sanitize_filename(filename, safe_name, sizeof(safe_name));
    if (safe_name[0] == '\0') {
        send_line(clientsock, "ERR invalid filename");
        sem_post(&file_semaphore);
        return;
    }

    char path[512];
    snprintf(path, sizeof(path), "uploads/%s", safe_name);

    FILE* fp = fopen(path, "wb");
    if (!fp) {
        perror("Error opening file");
        send_line(clientsock, "ERR cannot open file for writing");
        sem_post(&file_semaphore);
        return;
    }

    // Handshake: tell client we are ready, then expect SIZE <n>
    send_line(clientsock, "READY");

    char line[256];
    if (recv_line(clientsock, line, sizeof(line)) <= 0) {
        fclose(fp);
        sem_post(&file_semaphore);
        return;
    }

    unsigned long long total = 0ULL;
    if (sscanf(line, "SIZE %llu", &total) != 1) {
        send_line(clientsock, "ERR expected SIZE header");
        fclose(fp);
        sem_post(&file_semaphore);
        return;
    }

    write_file_to_disk_sized(clientsock, fp, total);
    fclose(fp);
    printf("File received and saved: %s (%llu bytes).\n", path, total);
    send_line(clientsock, "DONE");
    sem_post(&file_semaphore);
}

void handle_download(int clientsock, char* filename) {
    sem_wait(&file_semaphore);

    char safe_name[256];
    sanitize_filename(filename, safe_name, sizeof(safe_name));
    if (safe_name[0] == '\0') {
        send_line(clientsock, "ERR invalid filename");
        sem_post(&file_semaphore);
        return;
    }

    char path[512];
    snprintf(path, sizeof(path), "uploads/%s", safe_name);

    FILE* fp = fopen(path, "rb");
    if (!fp) {
        perror("Error opening file");
        send_line(clientsock, "ERR file not found");
        sem_post(&file_semaphore);
        return;
    }

    // Determine file size
    if (fseek(fp, 0, SEEK_END) != 0) {
        send_line(clientsock, "ERR cannot seek file");
        fclose(fp);
        sem_post(&file_semaphore);
        return;
    }
    long long sz = ftell(fp);
    if (sz < 0) sz = 0;
    rewind(fp);

    char header[128];
    snprintf(header, sizeof(header), "SIZE %llu", (unsigned long long)sz);
    send_line(clientsock, header);

    char line[64];
    if (recv_line(clientsock, line, sizeof(line)) <= 0) {
        fclose(fp);
        sem_post(&file_semaphore);
        return;
    }
    if (strcasecmp(line, "READY") != 0) {
        fclose(fp);
        sem_post(&file_semaphore);
        return;
    }

    send_file_to_client_sized(clientsock, fp, (unsigned long long)sz);
    fclose(fp);
    send_line(clientsock, "DONE");
    printf("File sent to client: %s (%llu bytes).\n", path, (unsigned long long)sz);
    sem_post(&file_semaphore);
}

void handle_screenshot(int clientsock) {
#ifdef __linux__
    int rc = system("gnome-screenshot -f /tmp/screenshot.png");
    if (rc != 0) {
        send_line(clientsock, "ERR failed to capture screenshot");
        return;
    }

    FILE* fp = fopen("/tmp/screenshot.png", "rb");
    if (!fp) {
        perror("Error opening screenshot file");
        send_line(clientsock, "ERR screenshot not available");
        return;
    }

    if (fseek(fp, 0, SEEK_END) != 0) {
        send_line(clientsock, "ERR cannot stat screenshot");
        fclose(fp);
        return;
    }
    long long sz = ftell(fp);
    if (sz < 0) sz = 0;
    rewind(fp);

    char header[128];
    snprintf(header, sizeof(header), "SIZE %llu", (unsigned long long)sz);
    send_line(clientsock, header);

    char line[64];
    if (recv_line(clientsock, line, sizeof(line)) <= 0) {
        fclose(fp);
        return;
    }
    if (strcasecmp(line, "READY") != 0) {
        fclose(fp);
        return;
    }

    send_file_to_client_sized(clientsock, fp, (unsigned long long)sz);
    fclose(fp);
    send_line(clientsock, "DONE");
    printf("Screenshot sent to client.\n");
#else
    send_line(clientsock, "ERR screenshot not supported on this OS");
#endif
}

void write_file_to_disk_sized(int clientsock, FILE* fp, unsigned long long total_bytes) {
    char filebuf[4096];
    unsigned long long remaining = total_bytes;
    while (remaining > 0) {
        size_t chunk = sizeof(filebuf);
        if (remaining < chunk) chunk = (size_t)remaining;
        int got = recv_exact(clientsock, filebuf, chunk);
        if (got <= 0) break;
        fwrite(filebuf, 1, (size_t)got, fp);
        remaining -= (unsigned long long)got;
    }
}

void send_file_to_client_sized(int clientsock, FILE* fp, unsigned long long total_bytes) {
    char filebuf[4096];
    unsigned long long remaining = total_bytes;
    while (remaining > 0) {
        size_t to_read = sizeof(filebuf);
        if (remaining < to_read) to_read = (size_t)remaining;
        size_t bytes = fread(filebuf, 1, to_read, fp);
        if (bytes == 0) break;
        if (send_all(clientsock, filebuf, bytes) < 0) break;
        remaining -= bytes;
    }
}

void send_reply_to_client(int clientsock, const char* message) {
    send_line(clientsock, message);
}

void log_message(const char* message) {
    pthread_mutex_lock(&log_mutex);
    printf("%s\n", message);
    pthread_mutex_unlock(&log_mutex);
}

void shutdown_server(int serverfd) {
    close(serverfd);
    log_message("Server shutdown complete.");
}

int ensure_uploads_dir() {
    struct stat st;
    if (stat("uploads", &st) == 0) {
        if (S_ISDIR(st.st_mode)) return 0;
        errno = ENOTDIR;
        return -1;
    }
    if (mkdir("uploads", 0755) == 0) return 0;
    return (errno == EEXIST) ? 0 : -1;
}

void sanitize_filename(const char* input, char* output, size_t out_size) {
    // Trim leading spaces
    while (*input == ' ' || *input == '\t' || *input == '\r' || *input == '\n') input++;
    // Copy basename only; reject any path separators
    const char* p = input;
    const char* base = p;
    for (; *p; ++p) {
        if (*p == '/' || *p == '\\' || *p == '\n' || *p == '\r' || *p == '\t') {
            if (*p == '/' || *p == '\\') base = p + 1;
        }
    }
    // Now copy base, removing dangerous characters
    size_t j = 0;
    for (const char* q = base; *q && j + 1 < out_size; ++q) {
        char c = *q;
        if (c == '/' || c == '\\' || c == ':' || c == '\n' || c == '\r' || c == '\t') continue;
        output[j++] = c;
    }
    output[j] = '\0';
}

int recv_line(int sock, char* buf, size_t maxlen) {
    size_t i = 0;
    while (i + 1 < maxlen) {
        char ch;
        ssize_t n = recv(sock, &ch, 1, 0);
        if (n <= 0) return (int)n;
        if (ch == '\n') break;
        if (ch == '\r') continue;
        buf[i++] = ch;
    }
    buf[i] = '\0';
    return (int)i;
}

int send_line(int sock, const char* line) {
    size_t len = strlen(line);
    if (send_all(sock, line, len) < 0) return -1;
    if (send_all(sock, "\n", 1) < 0) return -1;
    return 0;
}

ssize_t send_all(int sock, const void* buf, size_t len) {
    const char* p = (const char*)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(sock, p + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) break;
        sent += (size_t)n;
    }
    return (ssize_t)sent;
}

int recv_exact(int sock, void* buf, size_t len) {
    size_t recvd = 0;
    char* p = (char*)buf;
    while (recvd < len) {
        ssize_t n = recv(sock, p + recvd, len - recvd, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) break;
        recvd += (size_t)n;
    }
    return (int)recvd;
}
