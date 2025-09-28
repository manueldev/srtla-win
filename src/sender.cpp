/*
    srtla - SRT transport p#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <windows.h>
    #include <io.h>
    #include <process.h>
    #define getpid _getpid
    
    // getline declaration for Windows
    ssize_t getline(char **lineptr, size_t *n, FILE *stream);
    
    // Socket compatibility macros for Windowsh link aggregation, forked by IRLServer
    Copyright (C) 2020-2021 BELABOX project
    Copyright (C) 2025 IRLServer.com

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU Affero General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Affero General Public License for more details.

    You should have received a copy of the GNU Affero General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.
*/

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <time.h>
#include <fstream>

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <windows.h>
    #include <io.h>
    #include <process.h>
    #define getpid _getpid
    // Socket compatibility macros for Windows
    #define SENDTO(sock, buf, len, flags, addr, addrlen) \
        sendto(sock, (const char*)(buf), len, flags, addr, addrlen)
    #define RECVFROM(sock, buf, len, flags, addr, addrlen) \
        recvfrom(sock, (char*)(buf), len, flags, addr, addrlen)
    #define SETSOCKOPT(sock, level, optname, optval, optlen) \
        setsockopt(sock, level, optname, (const char*)(optval), optlen)
    // Helper function declarations
    inline void close_socket(int fd) {
        closesocket(fd);
    }
    #include "win_utils.h"
    // Signal handling for Windows
    #define SIGINT 2
    #define SIGTERM 15
    void signal_handler(int sig);
    BOOL WINAPI ConsoleHandler(DWORD dwType);
#else
    #include <unistd.h>
    #include <signal.h>
    #include <netdb.h>
    #include <sys/types.h>
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    inline void close_socket(int fd) {
        close(fd);
    }
    #define SENDTO(sock, buf, len, flags, addr, addrlen) \
        sendto(sock, buf, len, flags, addr, addrlen)
    #define RECVFROM(sock, buf, len, flags, addr, addrlen) \
        recvfrom(sock, buf, len, flags, addr, addrlen)
    #define SETSOCKOPT(sock, level, optname, optval, optlen) \
        setsockopt(sock, level, optname, optval, optlen)
#endif

#include <argparse/argparse.hpp>
#include "sender.h"

#ifdef _WIN32
// Windows signal handling
volatile int do_update_conns = 0;

BOOL WINAPI ConsoleHandler(DWORD dwType) {
    switch(dwType) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
            exit(0);
            return TRUE;
        default:
            return FALSE;
    }
}

void signal_handler(int sig) {
    // Not used in Windows version, handled by ConsoleHandler
}

void setup_signal_handling() {
    SetConsoleCtrlHandler(ConsoleHandler, TRUE);
}

#define SIGHUP 1  // Define SIGHUP for Windows compatibility
#else
void setup_signal_handling() {
    // Unix signal handling is set up in the main function
}
#endif

#define PKT_LOG_SZ 2048  // Increased from 256 to handle more packets
#define CONN_TIMEOUT 4
#define REG2_TIMEOUT 4
#define REG3_TIMEOUT 4
#define GLOBAL_TIMEOUT 10
#define IDLE_TIME 1

#define min(a, b) ((a < b) ? a : b)
#define max(a, b) ((a > b) ? a : b)
#define min_max(a, l, h) (max(min((a), (h)), (l)))

#define WINDOW_MIN 1
#define WINDOW_DEF 20
#define WINDOW_MAX 60
#define WINDOW_MULT 1000
#define WINDOW_DECR 100
#define WINDOW_INCR 30

#define LOG_PKT_INT 20

#ifdef _WIN32
// getline implementation for Windows
ssize_t getline(char **lineptr, size_t *n, FILE *stream) {
    static const size_t chunk_size = 64;
    char *line = *lineptr;
    size_t capacity = *n;
    size_t len = 0;
    int c;
    
    if (line == NULL || capacity == 0) {
        capacity = chunk_size;
        line = (char*)realloc(line, capacity);
        if (!line) return -1;
    }
    
    while ((c = fgetc(stream)) != EOF) {
        if (len + 1 >= capacity) {
            capacity *= 2;
            char *new_line = (char*)realloc(line, capacity);
            if (!new_line) {
                free(line);
                return -1;
            }
            line = new_line;
        }
        line[len++] = c;
        if (c == '\n') break;
    }
    
    if (len == 0 && c == EOF) {
        return -1;
    }
    
    line[len] = '\0';
    *lineptr = line;
    *n = capacity;
    return len;
}
#endif

typedef struct conn {
  struct conn *next;
  int fd;
  time_t last_rcvd;
  time_t last_sent;
  struct sockaddr src;
  int removed;
  int in_flight_pkts;
  int window;
  int pkt_idx;
  int pkt_log[PKT_LOG_SZ];
} conn_t;

char *source_ip_file = NULL;

struct addrinfo *addrs;

struct sockaddr srtla_addr, srt_addr;
socklen_t addr_len = sizeof(struct sockaddr_in);  // Will be updated in set_srtla_addr
conn_t *conns = NULL;
int listenfd;
int active_connections = 0;
int has_connected = 0;

conn_t *pending_reg2_conn = NULL;
time_t pending_reg_timeout = 0;

char srtla_id[SRTLA_ID_LEN];

/*

Async I/O support

*/
fd_set active_fds;
int max_act_fd = -1;

int add_active_fd(int fd) {
  if (fd < 0)
    return -1;

  if (fd > max_act_fd)
    max_act_fd = fd;
  FD_SET(fd, &active_fds);

  return 0;
}

int remove_active_fd(int fd) {
  if (fd < 0)
    return -1;

  FD_CLR(fd, &active_fds);

  return 0;
}

/*

srtla registration helpers

*/
int send_reg1(conn_t *c) {
  if (c->fd < 0)
    return -1;

  // spdlog::debug("%s (%p): sending REG1", print_addr(&c->src), (void*)c);
  char buf[MTU];
  uint16_t packet_type = htobe16(SRTLA_TYPE_REG1);
  memcpy(buf, &packet_type, sizeof(packet_type));
  memcpy(buf + sizeof(packet_type), srtla_id, SRTLA_ID_LEN);

  int ret = SENDTO(c->fd, buf, SRTLA_TYPE_REG1_LEN, 0, &srtla_addr, addr_len);
  if (ret != SRTLA_TYPE_REG1_LEN) {
    static int error_count = 0;
    if (error_count++ % 10 == 0) {  // Log every 10th error
      spdlog::debug("%s (%p): REG1 send failed, returned %d [error #%d]", 
                   print_addr(&c->src), (void*)c, ret, error_count);
    }
    return -1;
  }

  return 0;
}

int send_reg2(conn_t *c) {
  if (c->fd < 0)
    return -1;

  // spdlog::debug("%s (%p): sending REG2", print_addr(&c->src), (void*)c);
  char buf[SRTLA_TYPE_REG2_LEN];
  uint16_t packet_type = htobe16(SRTLA_TYPE_REG2);
  memcpy(buf, &packet_type, sizeof(packet_type));
  memcpy(buf + sizeof(packet_type), srtla_id, SRTLA_ID_LEN);

  int ret = SENDTO(c->fd, buf, SRTLA_TYPE_REG2_LEN, 0, &srtla_addr, addr_len);
  if (ret != SRTLA_TYPE_REG2_LEN) {
    static int error_count = 0;
    if (error_count++ % 10 == 0) {  // Log every 10th error
      spdlog::debug("%s (%p): REG2 send failed, returned %d [error #%d]", 
                   print_addr(&c->src), (void*)c, ret, error_count);
    }
    return -1;
  }
  return 0;
}

/*

Handling code for packets coming from the SRT caller

*/
void reg_pkt(conn_t *c, int32_t packet) {
  // Only log every 100th packet to reduce verbosity
  static int log_counter = 0;
  if (log_counter++ % 100 == 0) {
    // spdlog::debug("%s (%p) register packet %d at idx %d (logged every 100th)", 
    //               print_addr(&c->src), (void*)c, packet, c->pkt_idx);
  }
  c->pkt_log[c->pkt_idx] = packet;
  c->pkt_idx++;
  c->pkt_idx %= PKT_LOG_SZ;

  c->in_flight_pkts++;
}

int conn_timed_out(conn_t *c, time_t ts) {
  return (c->last_rcvd + CONN_TIMEOUT) < ts;
}

conn_t *select_conn() {
  conn_t *min_c = NULL;
  int max_score = -1;
  int max_window = 0;

  for (conn_t *c = conns; c != NULL; c = c->next) {
    if (c->window > max_window) {
      max_window = c->window;
    }
  }

  time_t t;
  assert(get_seconds(&t) == 0);

  for (conn_t *c = conns; c != NULL; c = c->next) {
    /* If we have some very slow links, we may be better off ignoring them
       However, we'd probably need to periodically re-probe them, otherwise
       a link disabled due to a momentary glitch might not ever get enabled
       again unless all the remaining links suffered from high packet loss
       at some point. */
    /*if (c->window < max_window / 5) {
      c->window++;
      continue;
    }*/

    if (conn_timed_out(c, t)) {
      spdlog::debug("%s (%p): is timed out, ignoring it", print_addr(&c->src),
                    (void*)c);
      continue;
    }

    int score = c->window / (c->in_flight_pkts + 1);
    if (score > max_score) {
      min_c = c;
      max_score = score;
    }
  }

  if (min_c) {
    min_c->last_sent = t;
  }

  return min_c;
}

void handle_srt_data(int fd) {
  char buf[MTU];
  socklen_t len = sizeof(srt_addr);
  int n = RECVFROM(fd, &buf, MTU, 0, &srt_addr, &len);

  conn_t *c = select_conn();
  if (c) {
    int32_t sn = get_srt_sn(buf, n);
    int ret = SENDTO(c->fd, &buf, n, 0, &srtla_addr, addr_len);
    if (ret == n) {
      if (sn >= 0) {
        reg_pkt(c, sn);
      }
    } else {
      /* If sending the packet fails, adjust the timestamp to disable the link
         until a reconnection is confirmed. 1 so connection_housekeeping()
         prints its message */
      c->last_rcvd = 1;
      spdlog::error("%s (%s): SENDTO() failed, disabling the connection",
                    print_addr(&c->src), (void*)c);
    }
  }
}

/*

Handling code for packets coming from the receiver

*/
int get_pkt_idx(int idx, int increment) {
  idx = idx + increment;
  if (idx < 0)
    idx += PKT_LOG_SZ;
  idx %= PKT_LOG_SZ;
  assert(idx >= 0 && idx < PKT_LOG_SZ);
  return idx;
}

void register_nak(int32_t packet) {
  static int32_t last_nak_packet = -1;
  static int consecutive_naks = 0;
  
  // Reduce verbosity by grouping consecutive NAKs
  if (packet == last_nak_packet + 1) {
    consecutive_naks++;
  } else {
    if (consecutive_naks > 0) {
      spdlog::debug("Didn't find %d consecutive NAKed packets (%d-%d) in our logs", 
                    consecutive_naks + 1, last_nak_packet - consecutive_naks, last_nak_packet);
    }
    consecutive_naks = 0;
  }
  last_nak_packet = packet;
  
  for (conn_t *c = conns; c != NULL; c = c->next) {
    int idx = get_pkt_idx(c->pkt_idx, -1);
    int searched = 0;
    for (int i = idx; i != c->pkt_idx && searched < PKT_LOG_SZ; i = get_pkt_idx(i, -1)) {
      if (c->pkt_log[i] == packet) {
        c->pkt_log[i] = -1;
        // It might be better to use exponential decay like this
        // c->window = c->window * 998 / 1000;
        c->window -= WINDOW_DECR;
        c->window = max(c->window, WINDOW_MIN * WINDOW_MULT);
        // spdlog::debug("%s (%p): found and processed NAKed packet %d",
        //               print_addr(&c->src), (void*)c, packet);
        return;
      }
      searched++;
    }
  }

  // Only log individual NAKs if they're not consecutive
  if (consecutive_naks == 0) {
    spdlog::debug("Didn't find NAKed packet %d in our logs", packet);
  }
}

void register_srtla_ack(int32_t ack) {
  int found = 0;

  for (conn_t *c = conns; c != NULL; c = c->next) {
    int idx = get_pkt_idx(c->pkt_idx, -1);
    for (int i = idx; i != c->pkt_idx && !found; i = get_pkt_idx(i, -1)) {
      if (c->pkt_log[i] == ack) {
        found = 1;
        if (c->in_flight_pkts > 0) {
          c->in_flight_pkts--;
        }
        c->pkt_log[i] = -1;

        if (c->in_flight_pkts * WINDOW_MULT > c->window) {
          c->window += WINDOW_INCR - 1;
        }

        break;
      }
    }

    if (c->last_rcvd != 0) {
      c->window += 1;
      c->window = min(c->window, WINDOW_MAX * WINDOW_MULT);
    }
  }
}

/*
  TODO after the sequence number overflows, we should probably also mark high
  sn packets as received. However, this shouldn't normally be an issue as SRTLA
  ACKs acknowledge each packet individually. Also, if the SRTLA ACK is lost,
  stale entries will be overwritten soon enough as pkt_log is a circular buffer
*/
void conn_register_srt_ack(conn_t *c, int32_t ack) {
  int count = 0;
  int idx = get_pkt_idx(c->pkt_idx, -1);
  for (int i = idx; i != c->pkt_idx; i = get_pkt_idx(i, -1)) {
    if (c->pkt_log[i] < ack) {
      c->pkt_log[i] = -1;
    } else {
      count++;
    }
  }
  c->in_flight_pkts = count;
}

void register_srt_ack(int32_t ack) {
  for (conn_t *c = conns; c != NULL; c = c->next) {
    conn_register_srt_ack(c, ack);
  }
}

void handle_srtla_data(conn_t *c) {
  char buf[MTU];

  int n = RECVFROM(c->fd, &buf, MTU, 0, NULL, NULL);
  if (n <= 0)
    return;

  time_t ts;
  get_seconds(&ts);

  uint16_t packet_type = get_srt_type(buf, n);

  /* Handling NGPs separately because we don't want them to update last_rcvd
     Otherwise they could be keeping failed connections marked active */
  if (packet_type == SRTLA_TYPE_REG_NGP) {
    /* NGP means the receiver has lost our group, so we need to re-register
     * Reset connection state and force re-registration */
    spdlog::info("%s (%p): Received REG_NGP, group lost on receiver. Re-registering...", 
                 print_addr(&c->src), (void*)c);
    
    // Reset connection state to force re-registration
    has_connected = 0;
    active_connections = 0;
    pending_reg2_conn = NULL;
    
    if (send_reg1(c) == 0) {
      pending_reg2_conn = c;
      pending_reg_timeout = ts + REG2_TIMEOUT;
    }
    return;

  } else if (packet_type == SRTLA_TYPE_REG2) {
    if (pending_reg2_conn == c) {
      char *id = &buf[2];
      if (memcmp(id, srtla_id, SRTLA_ID_LEN / 2) != 0) {
        spdlog::error("%s (%s): got a mismatching ID in SRTLA_REG2",
                      print_addr(&c->src), (void*)c);
        return;
      }

      spdlog::info("%s (%p): connection group registered", print_addr(&c->src),
                   (void*)c);
      memcpy(srtla_id, id, SRTLA_ID_LEN);

      /* Broadcast REG2 */
      for (conn_t *i = conns; i != NULL; i = i->next) {
        send_reg2(i);
      }

      pending_reg2_conn = NULL;
      pending_reg_timeout = ts + REG3_TIMEOUT;
    }
    return;
  }

  c->last_rcvd = ts;

  switch (packet_type) {
  case SRT_TYPE_ACK: {
    uint32_t last_ack = *((uint32_t *)&buf[16]);
    last_ack = be32toh(last_ack);
    register_srt_ack(last_ack);
    break;
  }

  case SRT_TYPE_NAK: {
    uint32_t *ids = (uint32_t *)buf;
    for (int i = 4; i < n / 4; i++) {
      uint32_t id = be32toh(ids[i]);
      if (id & (1 << 31)) {
        id = id & 0x7FFFFFFF;
        uint32_t last_id = be32toh(ids[i + 1]);
        for (int32_t lost = id; lost <= last_id; lost++) {
          register_nak(lost);
        }
        i++;
      } else {
        register_nak(id);
      }
    }
    break;
  }

  // srtla packets below, don't send to SRT
  case SRTLA_TYPE_ACK: {
    uint32_t *acks = (uint32_t *)buf;
    static uint32_t first_ack_in_batch = 0;
    static int ack_count = 0;
    
    for (int i = 1; i < n / 4; i++) {
      uint32_t id = be32toh(acks[i]);
      
      if (ack_count == 0) {
        first_ack_in_batch = id;
      }
      ack_count++;
      
      // Log every 50th ACK or at the end of a batch
      if (ack_count % 50 == 0) {
        // spdlog::debug("%s (%p): processed %d ACKs (%d-%d)", 
        //              print_addr(&c->src), (void*)c, ack_count, 
        //              first_ack_in_batch, id);
        ack_count = 0;
      }
      
      register_srtla_ack(id);
    }
    return;
  }
  case SRTLA_TYPE_KEEPALIVE:
    // spdlog::debug("%s (%p): got a keepalive", print_addr(&c->src), (void*)c);
    return; // don't send to SRT

  case SRTLA_TYPE_REG3:
    if (!has_connected) {
      has_connected = 1;
      active_connections++;
      spdlog::info("%s (%p): connection established", print_addr(&c->src),
                   (void*)c);
    }
    return;
  } // switch

  SENDTO(listenfd, &buf, n, 0, &srt_addr, addr_len);
}

/*

Connection and socket management

*/
conn_t *conn_find_by_src(struct sockaddr *src) {
  for (conn_t *c = conns; c != NULL; c = c->next) {
    if (memcmp(src, &c->src, sizeof(*src)) == 0) {
      return c;
    }
  }

  return NULL;
}

int setup_conns(char *source_ip_file) {
  FILE *config = fopen(source_ip_file, "r");
  if (config == NULL) {
    spdlog::critical("Failed to open the source ip file %s", source_ip_file);
    exit(EXIT_FAILURE);
  }

  int count = 0;
  char *line = NULL;
  size_t line_len = 0;
  while (getline(&line, &line_len, config) >= 0) {
    char *nl;
    if ((nl = strchr(line, '\n'))) {
      *nl = '\0';
    }

    struct sockaddr src;

    int ret = parse_ip((struct sockaddr_in *)&src, line);
    if (ret == 0) {
      conn_t *c = conn_find_by_src(&src);
      if (c == NULL) {
        conn_t *c = static_cast<conn_t *>(calloc(1, sizeof(conn_t)));
        assert(c != NULL);

        c->src = src;
        c->fd = -1;
        c->window = WINDOW_DEF * WINDOW_MULT;

        c->next = conns;
        conns = c;

        count++;

        spdlog::info("Added connection via %s (%p)", print_addr(&c->src),
                     (void*)c);
      } else {
        c->removed = 0;
      }
    }
  }
  if (line)
    free(line);

  fclose(config);

  return count;
}

void update_conns(char *source_ip_file) {
  for (conn_t *c = conns; c != NULL; c = c->next) {
    c->removed = 1;
  }

  setup_conns(source_ip_file);

  conn_t **prev = &conns;
  conn_t *next;
  for (conn_t *c = conns; c != NULL; c = next) {
    next = c->next;
    if (c->removed) {
      spdlog::info("Removed connection via %s (%p)", print_addr(&c->src),
                   (void*)c);

      if (c == pending_reg2_conn) {
        pending_reg2_conn = NULL;
      }

      remove_active_fd(c->fd);
      close(c->fd);
      *prev = c->next;
      free(c);
    } else {
      prev = &c->next;
    }
  }
}

void schedule_update_conns(int signal) { do_update_conns = 1; }

int open_socket(conn_t *c, int quiet) {
  if (c->fd >= 0) {
    remove_active_fd(c->fd);
    close(c->fd);
    c->fd = -1;
  }

  // Set up the socket
#ifdef _WIN32
  int fd = socket_nonblock_win(AF_INET, SOCK_DGRAM, 0);
#else
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
#endif
  if (fd < 0) {
    spdlog::error("Failed to open a socket");
    return -1;
  }
  int bufsize = SEND_BUF_SIZE;
  int ret = SETSOCKOPT(fd, SOL_SOCKET, SO_SNDBUF, &bufsize, sizeof(bufsize));
  if (ret != 0) {
    spdlog::error("Failed to set send buffer size (%d bytes)", bufsize);
    goto err;
  }

  // Bind it to the source address
  ret = bind(fd, &c->src, sizeof(c->src));
  if (ret != 0) {
    if (!quiet) {
      spdlog::error("Failed to bind to the source address %s",
                    print_addr(&c->src));
    }
    goto err;
  }

  add_active_fd(fd);
  c->fd = fd;

  return 0;

err:
  close(fd);
  return -1;
}

int open_conns(const char *host, const char *port) {
  // Check that we can actually open & bind at least one socket
  int opened = 0;
  for (conn_t *c = conns; c != NULL; c = c->next) {
    if (open_socket(c, 0) == 0) {
      opened++;
    }
  }
  return opened;
}

/*

Connection housekeeping

*/
void set_srtla_addr(struct addrinfo *addr) {
  memcpy(&srtla_addr, addr->ai_addr, addr->ai_addrlen);
  addr_len = addr->ai_addrlen;
  spdlog::info("Trying to connect to %s:%d...", print_addr(&srtla_addr), port_no(&srtla_addr));
}

void send_keepalive(conn_t *c) {
  // spdlog::debug("%s (%p): sending keepalive", print_addr(&c->src), (void*)c);
  uint16_t pkt = htobe16(SRTLA_TYPE_KEEPALIVE);
  // ignoring the result on purpose
  SENDTO(c->fd, &pkt, sizeof(pkt), 0, &srtla_addr, addr_len);
}

#define KEEPALIVE_CHECK_INT 2 // seconds - check for connection loss more frequently

void check_connection_health(time_t current_time) {
  static time_t last_health_check = 0;
  static time_t first_keepalive_sent = 0;
  
  if (last_health_check != 0 && (current_time - last_health_check) < KEEPALIVE_CHECK_INT) {
    return;
  }
  last_health_check = current_time;
  
  // If we think we're connected but haven't received anything recently, 
  // send keepalives to test the connection
  if (has_connected) {
    bool any_recent_activity = false;
    for (conn_t *c = conns; c != NULL; c = c->next) {
      if (c->fd >= 0 && c->last_rcvd > 0 && 
          (current_time - c->last_rcvd) < CONN_TIMEOUT) {
        any_recent_activity = true;
        break;
      }
    }
    
    if (!any_recent_activity) {
      // No recent activity - send keepalives to test connection
      for (conn_t *c = conns; c != NULL; c = c->next) {
        if (c->fd >= 0) {
          send_keepalive(c);
        }
      }
      
      // If we've been sending keepalives for too long without response,
      // assume the receiver has lost our group
      if (first_keepalive_sent == 0) {
        first_keepalive_sent = current_time;
      } else if ((current_time - first_keepalive_sent) > (CONN_TIMEOUT * 2)) {
        spdlog::info("No response to keepalives for %d seconds, assuming group lost on receiver. Forcing re-registration...", 
                     CONN_TIMEOUT * 2);
        
        // Reset connection state to force complete re-registration
        has_connected = 0;
        active_connections = 0;
        pending_reg2_conn = NULL;
        first_keepalive_sent = 0;
        
        // Reset all connection states
        for (conn_t *c = conns; c != NULL; c = c->next) {
          c->last_rcvd = 0;
          c->last_sent = 0;
        }
      }
    } else {
      // Reset the keepalive timer since we have recent activity
      first_keepalive_sent = 0;
    }
  }
}

#define HOUSEKEEPING_INT 1000 // ms
void connection_housekeeping() {
  static uint64_t all_failed_at = 0;
  /* We use milliseconds here because with a seconds timer we may be
     resending a second REG2 very soon after the first one, depending
     on when the first execution happens within the seconds interval */
  static uint64_t last_ran = 0;
  uint64_t ms;
  assert(get_ms(&ms) == 0);
  
  // Allow immediate execution for the first run or if enough time has passed
  if (last_ran != 0 && (last_ran + HOUSEKEEPING_INT) > ms) {
    return;
  }

  time_t time = (time_t)(ms / 1000);

  active_connections = 0;

  if (pending_reg2_conn && time > pending_reg_timeout) {
    pending_reg2_conn = NULL;
  }

  for (conn_t *c = conns; c != NULL; c = c->next) {
    if (c->fd < 0) {
      open_socket(c, 1);
      continue;
    }

    if (conn_timed_out(c, time) || c->last_rcvd == 0) {
      // Only log timeout occasionally to reduce spam
      static conn_t *last_timed_out_conn = NULL;
      static int timeout_log_count = 0;
      if (last_timed_out_conn != c || timeout_log_count++ % 100 == 0) {
        // spdlog::debug("%s (%p): connection timed out or new (last_rcvd=%llu, time=%ld)", 
        //               print_addr(&c->src), (void*)c, c->last_rcvd, time);
        last_timed_out_conn = c;
      }
      
      /* When we first detect the connection having failed,
         we reset its status and print a message */
      if (c->last_rcvd > 0) {
        spdlog::info("%s (%p): connection failed, attempting to reconnect",
                     print_addr(&c->src), (void*)c);
        c->last_rcvd = 0;
        c->last_sent = 0;
        c->window = WINDOW_MIN * WINDOW_MULT;
        c->in_flight_pkts = 0;
        for (int i = 0; i < PKT_LOG_SZ; i++) {
          c->pkt_log[i] = -1;
        }
      }

      if (pending_reg2_conn == NULL) {
        /* As the connection has timed out on our end, the receiver might have
           garbage collected it. Try to re-establish it rather than send a
           keepalive */
        static int reg2_log_count = 0;
        if (reg2_log_count++ % 50 == 0) {  // Log every 50th REG2 attempt
          // spdlog::debug("%s (%p): sending REG2 (new connection) [%d]", 
          //              print_addr(&c->src), (void*)c, reg2_log_count);
        }
        send_reg2(c);
        pending_reg2_conn = c;
        pending_reg_timeout = time + REG2_TIMEOUT;
      } else if (pending_reg2_conn == c) {
        static int reg1_log_count = 0;
        if (reg1_log_count++ % 50 == 0) {  // Log every 50th REG1 attempt
          // spdlog::debug("%s (%p): sending REG1 (pending) [%d]", 
          //              print_addr(&c->src), (void*)c, reg1_log_count);
        }
        send_reg1(c);
      }
      continue;
    }

    /* If a connection has received data in the last CONN_TIMEOUT seconds,
       then it's active */
    active_connections++;

    if ((c->last_sent + IDLE_TIME) < time) {
      send_keepalive(c);
    }
  }

  if (active_connections == 0) {
    if (all_failed_at == 0) {
      all_failed_at = ms;
    }

    if (has_connected) {
      spdlog::error("warning: no available connections");
    }

    // Timeout when all connections have failed
    if (ms > (all_failed_at + (GLOBAL_TIMEOUT * 1000))) {
      if (has_connected) {
        spdlog::info("All connections lost for %d seconds, assuming group lost on receiver. Forcing re-registration...", 
                     GLOBAL_TIMEOUT);
        
        // Reset connection state to force complete re-registration
        has_connected = 0;
        active_connections = 0;
        pending_reg2_conn = NULL;
        all_failed_at = 0;
        
        // Reset all connection states
        for (conn_t *c = conns; c != NULL; c = c->next) {
          c->last_rcvd = 0;
          c->last_sent = 0;
        }
        
        return; // Let the next iteration handle re-registration
      }

      spdlog::error("Failed to establish any initial connections to %s",
                    print_addr(&srtla_addr));

      // Walk through the list of resolved addresses
      if (addrs->ai_next) {
        addrs = addrs->ai_next;
        set_srtla_addr(addrs);
        all_failed_at = 0;
      } else {
        exit(EXIT_FAILURE);
      }
    }
  } else {
    all_failed_at = 0;
  }

  last_ran = ms;
}

inline std::vector<char> get_random_bytes(size_t size) {
  std::vector<char> ret;
  ret.resize(size);

  std::ifstream f("/dev/urandom");
  f.read(ret.data(), size);
  assert(f); // Failed to read fully!
  f.close();

  return ret;
}

int main(int argc, char **argv) {
#ifdef _WIN32
  // Initialize Winsock for Windows
  if (winsock_init() != 0) {
    spdlog::critical("Winsock initialization failed");
    exit(EXIT_FAILURE);
  }
  
  // Set up signal handling for Windows
  setup_signal_handling();
#else
  // Unix signal handling will be set up later
#endif

  argparse::ArgumentParser args("srtla_send", VERSION);
  // SRT_LISTEN_PORT SRTLA_HOST SRTLA_PORT BIND_IPS_FILE
  args.add_argument("listen_port")
      .help("Port to bind the SRT socket to")
      .default_value((uint16_t)5000)
      .scan<'d', uint16_t>();
  args.add_argument("srtla_host")
      .help("Hostname of the upstream SRTLA server")
      .default_value(std::string{"127.0.0.1"});
  args.add_argument("srtla_port")
      .help("Port of the upstream SRTLA server")
      .default_value((uint16_t)5001)
      .scan<'d', uint16_t>();
  args.add_argument("ips_file")
      .help("File containing the source IP addresses")
      .default_value(std::string{"/tmp/srtla_ips"});
  args.add_argument("--verbose")
      .help("Enable verbose logging")
      .default_value(false)
      .implicit_value(true);

  try {
    args.parse_args(argc, argv);
  } catch (const std::runtime_error &err) {
    std::cerr << err.what() << std::endl;
    std::cerr << args;
    std::exit(1);
  }
  if (args.get<bool>("--verbose"))
    spdlog::set_level(spdlog::level::debug);
  else
    spdlog::set_level(spdlog::level::info);

  std::string ips_file = args.get<std::string>("ips_file");
  source_ip_file = (char *)ips_file.c_str();
  int conn_count = setup_conns(source_ip_file);
  if (conn_count <= 0) {
    spdlog::critical("Failed to parse any IP addresses in %s", source_ip_file);
    exit(EXIT_FAILURE);
  }

  struct sockaddr_in listen_addr;

  int port = args.get<uint16_t>("listen_port");

  // Read a random connection group id for this session
  auto srtla_id = get_random_bytes(SRTLA_ID_LEN / 2);
  
  FD_ZERO(&active_fds);

  listen_addr.sin_family = AF_INET;
  listen_addr.sin_addr.s_addr = INADDR_ANY;
  listen_addr.sin_port = htons(port);
  listenfd = socket(AF_INET, SOCK_DGRAM, 0);
  if (listenfd < 0) {
    spdlog::critical("Failed to create a socket");
    exit(EXIT_FAILURE);
  }

  int ret =
      bind(listenfd, (struct sockaddr *)&listen_addr, sizeof(listen_addr));
  if (ret < 0) {
    spdlog::critical("Failed to bind to port %d", port);
    exit(EXIT_FAILURE);
  }
  add_active_fd(listenfd);

  std::string srtla_host = args.get<std::string>("srtla_host");
  std::string srtla_port = std::to_string(args.get<uint16_t>("srtla_port"));
  spdlog::info("Attempting to connect to SRTLA server at %s:%s", srtla_host.c_str(), srtla_port.c_str());
  
  int connected = open_conns(srtla_host.c_str(), srtla_port.c_str());
  if (connected < 1) {
    spdlog::critical("Failed to open and bind to any of the IP addresses in %s",
                     source_ip_file);
    exit(EXIT_FAILURE);
  }
  spdlog::info("Successfully opened %d connections", connected);

  // Resolve the address of the receiver
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  // spdlog::debug("Resolving hostname %s:%s", srtla_host.c_str(), srtla_port.c_str());
  ret = getaddrinfo(srtla_host.c_str(), srtla_port.c_str(), &hints, &addrs);
  if (ret != 0) {
    spdlog::critical("Failed to resolve %s: %s", srtla_host, gai_strerror(ret));
    exit(EXIT_FAILURE);
  }

  set_srtla_addr(addrs);

#ifndef _WIN32
  signal(SIGHUP, schedule_update_conns);
#endif

  int info_int = LOG_PKT_INT;

  while (1) {
    if (do_update_conns) {
      update_conns(source_ip_file);
      do_update_conns = 0;
    }

    connection_housekeeping();
    
    // Check connection health and force re-registration if needed
    time_t current_time;
    if (get_seconds(&current_time) == 0) {
      check_connection_health(current_time);
    }

    fd_set read_fds = active_fds;
    struct timeval to = {.tv_sec = 0, .tv_usec = 200 * 1000};
    ret = select(FD_SETSIZE, &read_fds, NULL, NULL, &to);

    if (ret > 0) {
      if (FD_ISSET(listenfd, &read_fds)) {
        handle_srt_data(listenfd);
      }

      for (conn_t *c = conns; c != NULL; c = c->next) {
        if (c->fd >= 0 && FD_ISSET(c->fd, &read_fds)) {
          handle_srtla_data(c);
        }
      }
    } // ret > 0

    info_int--;
    if (info_int == 0) {
      for (conn_t *c = conns; c != NULL; c = c->next) {
        spdlog::debug("%s (%p): in flight: %d, window: %d, last_rcvd %llu",
                     print_addr(&c->src), (void*)c, c->in_flight_pkts,
                     c->window, c->last_rcvd);
      }
      info_int = LOG_PKT_INT * 10;  // Log every 10 seconds instead of every second
    }
  } // while(1);
}