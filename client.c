#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <errno.h>

#define PORT 8080

int init_client_socket();
void send_message_to_server(int clientfd, const char* message);
void handle_upload(int clientfd, const char* filename);
void handle_download(int clientfd, const char* filename);
void handle_screenshot(int clientfd);
int receive_exact_file(int clientfd, const char* filename, unsigned long long total);
void receive_message_from_server(int clientfd);
void close_client_connection(int clientfd);
int recv_line(int sock, char* buf, size_t maxlen);
int send_line(int sock, const char* line);
ssize_t send_all(int sock, const void* buf, size_t len);
int recv_exact(int sock, void* buf, size_t len);

int main() {
    int clientfd = init_client_socket();
    char buffer[1024] = {0};

    recv_line(clientfd, buffer, sizeof(buffer));
    printf("Server: %s\n", buffer);

    memset(buffer, 0, sizeof(buffer));
    printf("Enter username: ");
    fgets(buffer, sizeof(buffer), stdin);
    buffer[strcspn(buffer, "\n")] = '\0';
    send_line(clientfd, buffer);

    memset(buffer, 0, sizeof(buffer));
    recv_line(clientfd, buffer, sizeof(buffer));
    printf("Server: %s\n", buffer);

    memset(buffer, 0, sizeof(buffer));
    printf("Enter password: ");
    fgets(buffer, sizeof(buffer), stdin);
    buffer[strcspn(buffer, "\n")] = '\0';
    send_line(clientfd, buffer);

    memset(buffer, 0, sizeof(buffer));
    recv_line(clientfd, buffer, sizeof(buffer));
    printf("Server: %s\n", buffer);

    if (strncmp(buffer, "Authentication failed", 21) == 0) {
        printf("Disconnected: Authentication failed.\n");
        close(clientfd);
        exit(1);
    }

    printf("Authentication successful. You can now send commands.\n");

    const char* prompt = "Available Commands:\n- send message (default)\n- download <filename>\n- upload <filename>\n- screenshot\n- exit\n";
    printf("%s", prompt);

    while (1) {
        memset(buffer, 0, sizeof(buffer));
        printf("Enter message: ");
        fgets(buffer, sizeof(buffer), stdin);
        buffer[strcspn(buffer, "\n")] = '\0';

        if (strncmp(buffer, "upload ", 7) == 0) {
            char* filename = buffer + 7;
            handle_upload(clientfd, filename);
            continue;
        }

        if (strncmp(buffer, "download ", 9) == 0) {
            char* filename = buffer + 9;
            handle_download(clientfd, filename);
            continue;
        }

        if (strcmp(buffer, "screenshot") == 0) {
            handle_screenshot(clientfd);
            continue;
        } else {
            send_message_to_server(clientfd, buffer);
        }

        if (strcmp(buffer, "exit") == 0) {
            printf("Exiting client...\n");
            break;
        }

        receive_message_from_server(clientfd);
    }

    close_client_connection(clientfd);
    return 0;
}

int init_client_socket() {
    int clientfd;
    struct sockaddr_in server_addr;

    clientfd = socket(AF_INET, SOCK_STREAM, 0);
    if (clientfd < 0) {
        perror("Error while creating socket");
        exit(1);
    }

    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    server_addr.sin_port = htons(PORT);

    if (connect(clientfd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("Connection failed");
        exit(1);
    }

    return clientfd;
}

void send_message_to_server(int clientfd, const char* message) {
    send_line(clientfd, message);
}

void handle_upload(int clientfd, const char* filename) {
    FILE* fp = fopen(filename, "rb");
    if (!fp) {
        perror("File open failed");
        return;
    }

    char buffer[1024];
    snprintf(buffer, sizeof(buffer), "upload %s", filename);
    send_line(clientfd, buffer);

    // Wait for READY
    if (recv_line(clientfd, buffer, sizeof(buffer)) <= 0) { fclose(fp); return; }
    if (strncmp(buffer, "READY", 5) != 0) { printf("Server: %s\n", buffer); fclose(fp); return; }

    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return; }
    long long sz = ftell(fp);
    if (sz < 0) { fclose(fp); return; }
    rewind(fp);
    snprintf(buffer, sizeof(buffer), "SIZE %llu", (unsigned long long)sz);
    send_line(clientfd, buffer);

    char filebuf[4096];
    size_t bytes;
    while ((bytes = fread(filebuf, 1, sizeof(filebuf), fp)) > 0) {
        if (send_all(clientfd, filebuf, bytes) < 0) break;
    }

    if (recv_line(clientfd, buffer, sizeof(buffer)) > 0) {
        if (strncmp(buffer, "DONE", 4) == 0) {
            printf("File sent.\n");
        } else {
            printf("Server: %s\n", buffer);
        }
    }
    fclose(fp);
}

void handle_download(int clientfd, const char* filename) {
    char buffer[1024];
    snprintf(buffer, sizeof(buffer), "download %s", filename);
    send_line(clientfd, buffer);

    if (recv_line(clientfd, buffer, sizeof(buffer)) <= 0) return;
    unsigned long long total = 0ULL;
    if (sscanf(buffer, "SIZE %llu", &total) != 1) { printf("Server: %s\n", buffer); return; }
    send_line(clientfd, "READY");
    if (receive_exact_file(clientfd, filename, total) == 0) {
        printf("File downloaded successfully.\n");
    }
}

void handle_screenshot(int clientfd) {
    send_line(clientfd, "screenshot");
    char header[256];
    if (recv_line(clientfd, header, sizeof(header)) <= 0) return;
    unsigned long long total = 0ULL;
    if (sscanf(header, "SIZE %llu", &total) != 1) { printf("Server: %s\n", header); return; }
    send_line(clientfd, "READY");
    if (receive_exact_file(clientfd, "screenshot.png", total) == 0) {
        printf("File downloaded successfully.\n");
    }
}

int receive_exact_file(int clientfd, const char* filename, unsigned long long total) {
    FILE* fp = fopen(filename, "wb");
    if (!fp) { perror("Error opening file for writing"); return -1; }
    char buf[4096];
    unsigned long long remaining = total;
    while (remaining > 0) {
        size_t want = sizeof(buf);
        if (remaining < want) want = (size_t)remaining;
        int got = recv_exact(clientfd, buf, want);
        if (got <= 0) { fclose(fp); return -1; }
        fwrite(buf, 1, (size_t)got, fp);
        remaining -= (unsigned long long)got;
    }
    fclose(fp);
    char line[64];
    if (recv_line(clientfd, line, sizeof(line)) > 0) {
        if (strncmp(line, "DONE", 4) == 0) return 0;
        printf("Server: %s\n", line);
    }
    return -1;
}

void receive_message_from_server(int clientfd) {
    char buffer[1024];
    memset(buffer, 0, sizeof(buffer));
    recv_line(clientfd, buffer, sizeof(buffer));
    printf("Server: %s\n", buffer);
}

void close_client_connection(int clientfd) {
    close(clientfd);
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

