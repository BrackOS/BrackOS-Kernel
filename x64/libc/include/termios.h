#ifndef _TERMIOS_H
#define _TERMIOS_H
typedef unsigned int tcflag_t;
typedef unsigned char cc_t;
typedef unsigned int speed_t;
#define NCCS 19
struct termios { tcflag_t c_iflag, c_oflag, c_cflag, c_lflag; cc_t c_line; cc_t c_cc[NCCS]; };
#define VINTR 0
#define VERASE 2
#define VEOF 4
#define VTIME 5
#define VMIN 6
#define ISIG 0x0001
#define ICANON 0x0002
#define ECHO 0x0008
#define IXON 0x0400
#define ICRNL 0x0100
#define OPOST 0x0001
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
int tcgetattr(int fd, struct termios *t);
int tcsetattr(int fd, int act, const struct termios *t);
void cfmakeraw(struct termios *t);
#endif
