#pragma once
class Runtime;
int open_api();
void serve_api(int socket_fd, Runtime& runtime);
