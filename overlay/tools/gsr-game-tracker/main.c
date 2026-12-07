#include "native_games.h"
#include "game_name.h"

#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <string.h>
#include <stdbool.h>
#include <locale.h>

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define MAX_GAMES 32

typedef struct {
    DWORD pid;
    HANDLE process;
} tracked_game;

static tracked_game games[MAX_GAMES];
static int game_count = 0;

static void wide_to_utf8(char *dst, size_t dst_size, const WCHAR *src) {
    if (dst_size == 0)
        return;
    const int written = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, (int)dst_size, NULL, NULL);
    if (written <= 0)
        dst[0] = '\0';
}

/* Returns the executable file name (without directory) of |pid|. */
static bool get_process_name(DWORD pid, char *name, size_t name_size) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;

    WCHAR path[32768];
    DWORD length = (DWORD)(sizeof(path) / sizeof(path[0]));
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!ok)
        return false;

    const WCHAR *base = wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    wide_to_utf8(name, name_size, base);
    return name[0] != '\0';
}

static void strip_exe_suffix(char *name) {
    const size_t length = strlen(name);
    if (length > 4 && _stricmp(name + length - 4, ".exe") == 0)
        name[length - 4] = '\0';
}

/* Returns true if |pid| is a known native game/emulator. |game_name| receives
   the display name (the executable name if the game has no known name). */
static bool is_native_game_process(DWORD pid, char *game_name, size_t game_name_size) {
    char process_name[512];
    if (!get_process_name(pid, process_name, sizeof(process_name)))
        return false;

    const char *native_name = get_native_game_name(process_name, strlen(process_name));
    if (!native_name) {
        char without_exe[512];
        snprintf(without_exe, sizeof(without_exe), "%s", process_name);
        strip_exe_suffix(without_exe);
        native_name = get_native_game_name(without_exe, strlen(without_exe));
    }
    if (!native_name)
        return false;

    if (game_name && game_name_size > 0) {
        if (native_name[0] != '\0')
            snprintf(game_name, game_name_size, "%s", native_name);
        else
            snprintf(game_name, game_name_size, "%s", process_name);
    }
    return true;
}

static int find_slot_by_pid(DWORD pid) {
    for (int i = 0; i < MAX_GAMES; i++) {
        if (games[i].pid == pid)
            return i;
    }
    return -1;
}

static int find_free_slot(void) {
    for (int i = 0; i < MAX_GAMES; i++) {
        if (games[i].pid == 0)
            return i;
    }
    return -1;
}

static void add_game(DWORD pid, const char *name) {
    if (find_slot_by_pid(pid) >= 0)
        return;

    const int slot = find_free_slot();
    if (slot < 0)
        return;

    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    games[slot].pid = pid;
    games[slot].process = process;

    if (game_count++ == 0) {
        printf("Game launched %lu", (unsigned long)pid);
        if (name[0] != '\0')
            printf(" %s", name);
        printf("\n");
        fflush(stdout);
    }
}

static void remove_game_by_slot(int slot) {
    if (games[slot].process)
        CloseHandle(games[slot].process);
    games[slot].pid = 0;
    games[slot].process = NULL;
    if (--game_count == 0) {
        printf("Game exited\n");
        fflush(stdout);
    }
}

static void sweep_dead_games(void) {
    for (int i = 0; i < MAX_GAMES; i++) {
        if (games[i].pid == 0)
            continue;

        const bool dead = games[i].process && WaitForSingleObject(games[i].process, 0) == WAIT_OBJECT_0;
        if (dead)
            remove_game_by_slot(i);
    }
}

static void check_foreground_window(void) {
    const HWND window = GetForegroundWindow();
    if (!window)
        return;

    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == 0 || find_slot_by_pid(pid) >= 0)
        return;

    char game_name[512];
    if (is_native_game_process(pid, game_name, sizeof(game_name)))
        add_game(pid, game_name);
}

static bool check_pid(DWORD pid) {
    if (find_slot_by_pid(pid) >= 0)
        return true;
    return is_native_game_process(pid, NULL, 0);
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "C");

    /* Used to check if a window (by its process id) belongs to a game. Exits with 0 if it does, otherwise 1 */
    if (argc == 3 && strcmp(argv[1], "--check-pid") == 0) {
        char *end = NULL;
        const unsigned long pid = strtoul(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || pid == 0 || pid > 0xFFFFFFFFUL)
            return 1;
        return check_pid((DWORD)pid) ? 0 : 1;
    }

    memset(games, 0, sizeof(games));

    for (;;) {
        check_foreground_window();
        sweep_dead_games();
        Sleep(250);
    }

    return 0;
}

#else

#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <signal.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include <linux/connector.h>
#include <linux/cn_proc.h>

static void *gsr_memmem(const void *hstk, size_t hlen, const void *ndl, size_t nlen)
{
    if (!nlen) return (void *)hstk;
    if (hlen < nlen) return NULL;
    const unsigned char *h = hstk;
    const unsigned char *n = ndl;
    for (size_t i = 0, last = hlen - nlen; i <= last; ++i)
        if (h[i] == n[0] && memcmp(h + i, n, nlen) == 0)
            return (void *)(h + i);
    return NULL;
}

#define MAX_GAMES        32
#define ENVIRON_BUF_SIZE (64 * 1024)
#define CMDLINE_BUF_SIZE 4096
#define RECV_BUF_SIZE    8192

static pid_t games[MAX_GAMES]; /* 0 = empty slot */
static int   game_count = 0;
static char  environ_buf[ENVIRON_BUF_SIZE];
static char  cmdline_buf[CMDLINE_BUF_SIZE];
static char  recv_buf[RECV_BUF_SIZE];

typedef struct {
    const char *value; /* Null-terminated. Null if not defined in the process */
    size_t value_len;
} EnvVar;

typedef struct {
    EnvVar *value;
    const char *name;
    size_t name_len;
} EnvVarNamed;

typedef struct {
    EnvVar steam_overlay_game_id;
    EnvVar steam_app_id;
    EnvVar steam_game_id;
    EnvVar steam_base_folder;
    EnvVar steam_compat_app_id;
    EnvVar steam_compat_data_path;
    EnvVar umu_invocation_id;
    EnvVar umu_id;
    EnvVar heroic_app_name;
    EnvVar lutris_game_uuid;
    EnvVar portwine_exe;
} EnvVars;

static EnvVarNamed env_var_named_init(EnvVar *value, const char *name) {
    return (EnvVarNamed) {
        .value = value,
        .name = name,
        .name_len = strlen(name),
    };
}

static int find_slot_by_pid(pid_t pid) {
    for (int i = 0; i < MAX_GAMES; i++) {
        if (games[i] == pid)
            return i;
    }
    return -1;
}

static int find_free_slot(void) {
    for (int i = 0; i < MAX_GAMES; i++) {
        if (!games[i])
            return i;
    }
    return -1;
}

static void add_game(pid_t pid, const char *name) {
    int slot = find_free_slot();
    if (slot < 0) return;
    games[slot] = pid;
    if (game_count++ == 0) {
        printf("Game launched %d", (int)pid);
        if (name[0] != '\0')
            printf(" %s", name);

        printf("\n");
        fflush(stdout);
    }
}

static void remove_game_by_slot(int slot) {
    games[slot] = 0;
    if (--game_count == 0) {
        printf("Game exited\n");
        fflush(stdout);
    }
}

static void remove_game(pid_t pid) {
    int slot = find_slot_by_pid(pid);
    if (slot < 0) return;
    remove_game_by_slot(slot);
}

static ssize_t read_file(const char *path, char *buf, size_t size) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, size - 1);
    close(fd);
    if (n >= 0) buf[n] = '\0';
    return n;
}

static void read_environment_variables(const char *env, size_t env_size, EnvVars *env_vars) {
    const EnvVarNamed env_var_refs[] = {
        /* This is set for non-steam games added to steam library */
        env_var_named_init(&env_vars->steam_overlay_game_id, "SteamOverlayGameId"),
        /* This is set for regular steam apps */
        env_var_named_init(&env_vars->steam_app_id, "SteamAppId"),
        env_var_named_init(&env_vars->steam_game_id, "SteamGameId"),
        env_var_named_init(&env_vars->steam_base_folder, "STEAM_BASE_FOLDER"),
        env_var_named_init(&env_vars->steam_compat_app_id, "STEAM_COMPAT_APP_ID"),
        /* This is set for applications launched with proton, for example by the epic games launcher */
        env_var_named_init(&env_vars->steam_compat_data_path, "STEAM_COMPAT_DATA_PATH"),
        /* These are set by game launchers that run windows games with wine/proton */
        env_var_named_init(&env_vars->umu_invocation_id, "UMU_INVOCATION_ID"),
        env_var_named_init(&env_vars->umu_id, "UMU_ID"),
        env_var_named_init(&env_vars->heroic_app_name, "HEROIC_APP_NAME"),
        env_var_named_init(&env_vars->lutris_game_uuid, "LUTRIS_GAME_UUID"),
        env_var_named_init(&env_vars->portwine_exe, "portwine_exe"),
    };

    size_t index = 0;
    while (index < env_size) {
        const char *env_start = env + index;
        const char *env_end = memchr(env_start, '\0', env_size - index);
        if(!env_end)
            break;

        const size_t env_len = env_end - env_start;
        for(size_t i = 0; i < sizeof(env_var_refs) / sizeof(env_var_refs[0]); ++i) {
            const EnvVarNamed *env_var_ref = &env_var_refs[i];
            if(env_len >= env_var_ref->name_len + 1 && memcmp(env_start, env_var_ref->name, env_var_ref->name_len) == 0 && env_start[env_var_ref->name_len] == '=') {
                env_var_ref->value->value = env_start + env_var_ref->name_len + 1;
                env_var_ref->value->value_len = env_len - (env_var_ref->name_len + 1);
                break;
            }
        }

        index += env_len + 1;
    }
}

static size_t get_argv_len(const char *cmdline, size_t size) {
    const char *argv0_end = memchr(cmdline, '\0', size);
    if(argv0_end)
        return argv0_end - cmdline;
    else
        return 0;
}

static const char* memchr_reverse(const char *p, int c, size_t size) {
    for(size_t i = 0; i < size; ++i) {
        if(p[size - 1 - i] == c)
            return &p[size - 1 - i];
    }
    return NULL;
}

static bool memeql(const char *haystack, size_t haystack_size, const char *needle) {
    const size_t needle_size = strlen(needle);
    return haystack_size == needle_size && memcmp(haystack, needle, needle_size) == 0;
}

static const char* process_get_basename(const char *argv0, size_t argv0_len, size_t *basename_len) {
    *basename_len = 0;
    const char *base = memchr_reverse(argv0, '/', argv0_len);
    base = base ? base + 1 : argv0;
    *basename_len = argv0 + argv0_len - base;
    return base;
}

static bool is_wine_server(const char *process_basename, size_t process_basename_len) {
    return memeql(process_basename, process_basename_len, "wineserver");
}

static bool is_windows_system_process(const char *cmdline, size_t cmdline_len) {
    return !!gsr_memmem(cmdline, cmdline_len, "system32", 8);
}

static bool is_steam_tool(const char *process_name, size_t process_name_len) {
    return !!gsr_memmem(process_name, process_name_len, "Steam/bin", 9);
}

static bool is_blacklisted_application(const char *cmdline, size_t cmdline_len) {
    const char *names[] = { "/xalia.exe", "/d3ddriverquery", NULL };
    for(size_t i = 0; names[i]; ++i) {
        const char *name = names[i];
        if(gsr_memmem(cmdline, cmdline_len, name, strlen(name)))
            return true;
    }
    return false;
}

/* PortProton exports portwine_exe with an empty value in its launcher gui,
   so an environment variable is only a marker when it has a value */
static bool env_var_is_set(const EnvVar *env_var) {
    return env_var->value && env_var->value_len > 0;
}

/* Windows applications are only considered games when started by a game launcher,
   to not start replay for regular windows applications running under wine */
static bool is_launched_by_game_launcher(const EnvVars *env_vars) {
    return env_var_is_set(&env_vars->steam_overlay_game_id)
        || env_var_is_set(&env_vars->steam_compat_app_id)
        || env_var_is_set(&env_vars->steam_compat_data_path)
        || env_var_is_set(&env_vars->umu_invocation_id)
        || env_var_is_set(&env_vars->umu_id)
        || env_var_is_set(&env_vars->heroic_app_name)
        || env_var_is_set(&env_vars->lutris_game_uuid)
        || env_var_is_set(&env_vars->portwine_exe);
}

static bool has_game_arch_suffix(const char *process_basename, size_t process_basename_len) {
    static const char *suffixes[] = { ".x86_64", ".x64", ".x86" };
    for (int i = 0; i < 3; i++) {
        const size_t slen = strlen(suffixes[i]);
        if (process_basename_len >= slen && memcmp(process_basename + process_basename_len - slen, suffixes[i], slen) == 0)
            return true;
    }
    return false;
}

/* Environment variable values are null-terminated, so the returned value can be used as a string. Returns NULL if there is no app id */
static const char* get_app_id(const EnvVars *env_vars) {
    const EnvVar *candidates[] = {
        &env_vars->steam_app_id,
        &env_vars->steam_game_id,
        &env_vars->steam_compat_app_id,
        &env_vars->steam_overlay_game_id,
    };

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        if (is_valid_app_id(candidates[i]->value))
            return candidates[i]->value;
    }
    return NULL;
}

static void on_game_detected(pid_t pid, const EnvVars *env_vars, const char *native_game_name) {
    char name[512];
    name[0] = '\0';
    /* The name is only output for the first game */
    if (game_count == 0) {
        game_name_resolve(get_app_id(env_vars), env_vars->steam_base_folder.value, name, sizeof(name));
        if (name[0] == '\0' && native_game_name)
            snprintf(name, sizeof(name), "%s", native_game_name);
    }
    add_game(pid, name);
}

/*
    |out_env_vars| is set to the environment variables of the process if it's a game. They point into |environ_buf|.
    |out_native_game_name| is set to the name of the game if it's a native game, otherwise NULL.
*/
static bool is_game_process(pid_t pid, EnvVars *out_env_vars, const char **out_native_game_name) {
    char    path[64];
    ssize_t env_n, cmd_n;
    bool is_steam_app = false;

    snprintf(path, sizeof(path), "/proc/%d/environ", pid);
    env_n = read_file(path, environ_buf, sizeof(environ_buf));
    EnvVars env_vars = {0};

    *out_native_game_name = NULL;
    if (env_n > 0) {
        read_environment_variables(environ_buf, env_n, &env_vars);
        const char *appid = env_vars.steam_app_id.value;
        if (!appid) appid = env_vars.steam_game_id.value;
        if (!appid) appid = env_vars.steam_overlay_game_id.value;
        if (appid && appid[0] >= '1' && appid[0] <= '9') {
            *out_env_vars = env_vars;
            return true;
        }

        is_steam_app = env_vars.steam_base_folder.value || env_vars.steam_compat_app_id.value != NULL;
    }

    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    cmd_n = read_file(path, cmdline_buf, sizeof(cmdline_buf));
    if(cmd_n <= 0)
        return false;

    const char *argv0 = cmdline_buf;
    const size_t argv0_len = get_argv_len(cmdline_buf, cmd_n);

    const char *argv1 = cmdline_buf + argv0_len + 1;
    const size_t argv1_len = (size_t)cmd_n > argv0_len + 1 ? get_argv_len(argv1, cmd_n - (argv0_len + 1)) : 0;

    size_t process_basename_len = 0;
    const char *process_basename = process_get_basename(argv0, argv0_len, &process_basename_len);
    const char *native_game_name = get_native_game_name(process_basename, process_basename_len);

    if ((is_launched_by_game_launcher(&env_vars)
            || has_game_arch_suffix(process_basename, process_basename_len)
            || native_game_name)
        && !is_wine_server(process_basename, process_basename_len)
        && !memeql(argv1, argv1_len, "--version")
        && (!is_steam_app || env_vars.steam_overlay_game_id.value != NULL || env_vars.umu_invocation_id.value)
        && !is_windows_system_process(cmdline_buf, cmd_n)
        && !is_steam_tool(argv0, argv0_len)
        && !is_blacklisted_application(cmdline_buf, cmd_n))
    {
        *out_env_vars = env_vars;
        *out_native_game_name = native_game_name;
        return true;
    }
    return false;
}

static void check_process(pid_t pid) {
    if (find_slot_by_pid(pid) >= 0) return;

    EnvVars env_vars;
    const char *native_game_name = NULL;
    if (is_game_process(pid, &env_vars, &native_game_name))
        on_game_detected(pid, &env_vars, native_game_name);
}

/* Returns the parent pid of |pid|, or -1 on failure */
static pid_t get_parent_pid(pid_t pid) {
    char path[64];
    char stat_buf[1024];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    const ssize_t n = read_file(path, stat_buf, sizeof(stat_buf));
    if (n <= 0) return -1;

    /* The process name (second field) can contain spaces and parentheses, so the fields after it are found from the last ')' */
    const char *name_end = memchr_reverse(stat_buf, ')', n);
    if (!name_end) return -1;

    int ppid = -1;
    if (sscanf(name_end + 1, " %*c %d", &ppid) != 1)
        return -1;
    return ppid;
}

/* Returns true if |pid| or any of its parent processes is a game */
static bool is_pid_in_game_process_tree(pid_t pid) {
    /* Limit the depth in case of a (theoretically impossible) parent loop */
    for (int depth = 0; depth < 64 && pid > 1; ++depth) {
        EnvVars env_vars;
        const char *native_game_name = NULL;
        if (is_game_process(pid, &env_vars, &native_game_name))
            return true;
        pid = get_parent_pid(pid);
    }
    return false;
}

static void handle_proc_event(const struct proc_event *ev) {
    switch (ev->what) {
    case PROC_EVENT_EXEC:
        check_process(ev->event_data.exec.process_tgid);
        break;
    case PROC_EVENT_EXIT:
        /* Only act when the whole process (not just a thread) exits */
        if (ev->event_data.exit.process_pid == ev->event_data.exit.process_tgid)
            remove_game(ev->event_data.exit.process_tgid);
        break;
    default:
        break;
    }
}

static void process_netlink_msg(const char *buf, size_t len) {
    const struct nlmsghdr *nl = (const struct nlmsghdr *)buf;
    for (; NLMSG_OK(nl, (unsigned int)len); nl = NLMSG_NEXT(nl, len)) {
        if (nl->nlmsg_type == NLMSG_NOOP  ||
            nl->nlmsg_type == NLMSG_ERROR ||
            nl->nlmsg_type == NLMSG_OVERRUN)
            continue;
        if (nl->nlmsg_len < NLMSG_HDRLEN + sizeof(struct cn_msg))
            continue;
        const struct cn_msg *cn = (const struct cn_msg *)NLMSG_DATA(nl);
        if (cn->id.idx != CN_IDX_PROC || cn->id.val != CN_VAL_PROC)
            continue;
        if (cn->len < sizeof(struct proc_event))
            continue;
        if ((size_t)(nl->nlmsg_len - NLMSG_HDRLEN - sizeof(struct cn_msg)) < cn->len)
            continue;
        handle_proc_event((const struct proc_event *)cn->data);
    }
}

static int send_mcast_op(int sock, enum proc_cn_mcast_op op) {
    /* cn_msg ends with data[0], so we can't place fields after it in a struct.
     * Use a flat buffer and fill via pointers instead. */
    char buf[NLMSG_SPACE(sizeof(struct cn_msg) + sizeof(enum proc_cn_mcast_op))];
    memset(buf, 0, sizeof(buf));

    struct nlmsghdr *nl = (struct nlmsghdr *)buf;
    nl->nlmsg_len  = sizeof(buf);
    nl->nlmsg_type = NLMSG_DONE;
    nl->nlmsg_pid  = (unsigned int)getpid();

    struct cn_msg *cn = (struct cn_msg *)NLMSG_DATA(nl);
    cn->id.idx = CN_IDX_PROC;
    cn->id.val = CN_VAL_PROC;
    cn->len    = sizeof(enum proc_cn_mcast_op);
    memcpy(cn->data, &op, sizeof(op));

    return send(sock, buf, sizeof(buf), 0) < 0 ? -1 : 0;
}

static int setup_netlink(void) {
    int sock = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_CONNECTOR);
    if (sock < 0) {
        perror("socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_CONNECTOR)");
        return -1;
    }

    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    sa.nl_groups = CN_IDX_PROC;
    sa.nl_pid    = (unsigned int)getpid();

    if (bind(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        perror("bind");
        close(sock);
        return -1;
    }

    if (send_mcast_op(sock, PROC_CN_MCAST_LISTEN) < 0) {
        perror("send PROC_CN_MCAST_LISTEN");
        close(sock);
        return -1;
    }

    return sock;
}

static void sweep_dead_games(void) {
    for (int i = 0; i < MAX_GAMES; i++) {
        if (games[i] && kill(games[i], 0) < 0 && errno == ESRCH)
            remove_game_by_slot(i);
    }
}

static void scan_existing_processes(void) {
    DIR *d = opendir("/proc");
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *s = ent->d_name;
        if (*s < '1' || *s > '9') continue;
        pid_t pid = 0;
        for (; *s; s++) {
            if (*s < '0' || *s > '9') { pid = 0; break; }
            pid = pid * 10 + (*s - '0');
        }
        if (pid > 0) check_process(pid);
    }
    closedir(d);
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "C"); // Sigh... stupid C

    /* Used to check if a window (by its process id) belongs to a game. Exits with 0 if it does, otherwise 1 */
    if (argc == 3 && strcmp(argv[1], "--check-pid") == 0) {
        char *end = NULL;
        const long pid = strtol(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || pid <= 0 || pid > INT_MAX)
            return 1;
        return is_pid_in_game_process_tree((pid_t)pid) ? 0 : 1;
    }

    memset(games, 0, sizeof(games));

    int sock = setup_netlink();
    if (sock < 0) return 1;

    scan_existing_processes();

    for (;;) {
        ssize_t n = recv(sock, recv_buf, sizeof(recv_buf), MSG_TRUNC);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            } else if (errno == ENOBUFS) {
                sweep_dead_games();
                scan_existing_processes();
                continue;
            } else {
                perror("recv");
                break;
            }
        }

        if ((size_t)n > sizeof(recv_buf)) {
            /* Datagram larger than recv_buf was truncated; we may have lost events. */
            sweep_dead_games();
            scan_existing_processes();
            continue;
        }

        process_netlink_msg(recv_buf, (size_t)n);
    }

    send_mcast_op(sock, PROC_CN_MCAST_IGNORE);
    close(sock);
    return 0;
}

#endif
