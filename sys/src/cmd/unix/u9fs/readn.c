#include <plan9.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

long
readn(int f, void *av, long n)
{
	char *a;
	long m, t;

	a = av;
	t = 0;
	while(t < n){
		m = read(f, a+t, n-t);
		if(m <= 0){
			if(t == 0)
				return m;
			break;
		}
		t += m;
#ifdef TCP_QUICKACK
		/* Nagle may hold the rest of the request until we ACK. */
		if(t < n && f == 0){
			int on = 1;
			setsockopt(f, IPPROTO_TCP, TCP_QUICKACK, &on, sizeof on);
		}
#endif
	}
	return t;
}
