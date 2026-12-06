#ifndef ASPI_H
#define ASPI_H
/* Windows 98 and Me cannot open a drive or send it SCSI commands the way NT does, so there a disc is read
 * through an ASPI layer (wnaspi32.dll, as the original IsoPuzzle did). A device is named
 * "A<adapter>:T<target>:L<lun>" and stands in for a file descriptor: ASPI_FD + slot. */
#define ASPI_FD 1000

int  aspi_name(const char *s);      /* is s an ASPI device name? */
int  aspi_open(const char *name);   /* pseudo descriptor, or -1 with aspi_error() set */
int  aspi_exec(int fd, const unsigned char *cdb, int cl, void *buf, long len, int in);   /* 1 = completed OK */
int  aspi_list(char (*out)[64], int max, int need_disc);   /* CD-ROM drives, only those holding a disc if need_disc */
void aspi_tray(const char *name, int eject);               /* "" = the first CD-ROM drive */
void aspi_set_error(const char *msg);
const char *aspi_error(void);
#endif
