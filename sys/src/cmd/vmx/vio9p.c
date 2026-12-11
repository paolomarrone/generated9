#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <thread.h>
#include "dat.h"
#include "fns.h"
#include "virtio.h"

enum {
	Nqueue = 256,
	Maxmsg = 64*1024,
	Header = BIT32SZ+BIT8SZ+BIT16SZ,
};

typedef struct Pending Pending;
typedef struct V9p V9p;

struct Pending {
	VIOBuf *b;
	uchar type;
	ushort tag, oldtag;
};

struct V9p {
	QLock;	/* pending requests and their descriptors, never held over I/O */
	int fd, dead;
	uchar config[128];
	Pending req[Nqueue];	/* request order matters for flush(5) */
	int nreq;
};

static Pending*
lookup(V9p *p, int tag)
{
	int i;

	for(i=0; i<p->nreq; i++)
		if(p->req[i].tag == tag)
			return &p->req[i];
	return nil;
}

static int
answer(Pending *r, char *error)
{
	uchar buf[128];
	Fcall f;
	int n;

	if(r->b == nil)
		return 0;
	/* A flush never gets Rerror, even on disconnect. */
	f.type = r->type == Tflush ? Rflush : Rerror;
	f.tag = r->tag;
	f.ename = error;
	n = convS2M(&f,buf,sizeof buf);
	if(vioqrem(r->b,1) >= n)
		vioqwrite(r->b,buf,n);
	return viopublish(r->b);
}

static void
disconnect(VIODev *d)
{
	V9p *p;
	int i, irq;

	p = d->aux;
	irq = 0;
	qlock(p);
	p->dead = 1;
	for(i=0; i<p->nreq; i++)
		irq |= answer(&p->req[i],"i/o error");
	p->nreq = 0;
	qunlock(p);
	if(irq) vionotify(d);
}

/* Never wait for the server on reset. Retain the tags until their replies
 * arrive or a new 9P session supersedes them. */
static void
stop(VIODev *d)
{
	V9p *p;
	int i;

	p = d->aux;
	qlock(p);
	for(i=0; i<p->nreq; i++){
		viopublish(p->req[i].b);
		p->req[i].b = nil;
	}
	qunlock(p);
}

/* Linux matches 9P2000 errors literally. namec appends the failing path. */
static int
fixerror(uchar *buf, int n)
{
	Fcall f;
	char *s;

	if(n < Header+2 || GET16(buf,Header) != n-Header-2 || convM2S(buf,n,&f) != n)
		return n;
	if((s = strstr(f.ename,": '")) != nil)
		*s = 0;
	if(strcmp(f.ename,"File system read only") == 0)
		f.ename = "read only file system";
	return convS2M(&f,buf,Maxmsg);
}

static int
reply(V9p *p, uchar *buf, int n)
{
	Pending *r, *t, *w;
	int irq;

	r = lookup(p,GET16(buf,5));
	if(r == nil || (buf[4] != r->type+1 && buf[4] != Rerror))
		return -1;
	irq = 0;
	w = r;
	if(buf[4] == Rflush || buf[4] == Rversion){
		/* Rversion retires all earlier requests. Rflush also answers
		 * earlier flushes of the same request. Keep the others in order. */
		for(w=t=p->req; t<r; t++){
			if(buf[4] == Rversion || t->tag == r->oldtag)
				irq |= viopublish(t->b);
			else if(t->type == Tflush && t->oldtag == r->oldtag)
				irq |= answer(t,nil);
			else
				*w++ = *t;
		}
	}
	if(r->b != nil){
		if(vioqrem(r->b,1) < n)
			irq |= answer(r,"short reply buffer");
		else{
			vioqwrite(r->b,buf,n);
			irq |= viopublish(r->b);
		}
	}
	r++;
	memmove(w,r,(p->req+p->nreq-r)*sizeof *r);
	p->nreq -= r-w;
	return irq;
}

static void
replies(void *arg)
{
	VIODev *d;
	V9p *p;
	uchar *buf;
	int n, irq;

	d = arg;
	p = d->aux;
	buf = emalloc(Maxmsg);
	threadsetname("virtio 9p replies");
	while((n = read9pmsg(p->fd,buf,Maxmsg)) >= Header){
		if(buf[4] == Rerror)
			n = fixerror(buf,n);
		qlock(p);
		irq = reply(p,buf,n);
		qunlock(p);
		if(irq < 0) break;
		if(irq) vionotify(d);
	}
	disconnect(d);
	free(buf);
	threadexits(nil);
}

/* A broken service pipe is an I/O error for this device. */
static void
pipenote(void*, char *msg)
{
	if(strcmp(msg,"sys: write on closed pipe") == 0)
		noted(NCONT);
	noted(NDFLT);
}

static void
requests(void *arg)
{
	VIODev *d;
	V9p *p;
	Pending r;
	VIOBuf *b;
	uchar *buf;
	ulong n;
	int irq;

	d = arg;
	p = d->aux;
	buf = emalloc(Maxmsg);
	threadsetname("virtio 9p requests");
	notify(pipenote);
	for(;;){
		b = viogetbuf(d->qu,1);
		n = vioqread(b,buf,Maxmsg);
		if(n < Header || vioqrem(b,1) < Header){
			vioputbuf(b);
			continue;
		}
		r.b = b;
		r.type = buf[4];
		r.tag = GET16(buf,5);
		r.oldtag = r.type == Tflush && n == Header+2 ? GET16(buf,Header) : NOTAG;
		qlock(p);
		if((d->devstat & DRIVEROK) == 0)
			irq = viopublish(b);
		else if(p->dead)
			irq = answer(&r,"i/o error");
		else if(GET32(buf,0) != n || vioqrem(b,0) != 0 || (r.type&1)
		|| (r.type == Tflush && n != Header+2)
		|| (r.type == Tversion && (n < Header+6 || GET16(buf,Header+4) != n-Header-6)))
			irq = answer(&r,"bad 9P request");
		else if(lookup(p,r.tag) != nil || p->nreq == nelem(p->req))
			irq = answer(&r,"9P tag in use");
		else{
			p->req[p->nreq++] = r;
			qunlock(p);
			/* From here on only the private copy belongs to us. */
			if(r.type == Tversion && GET32(buf,Header) > Maxmsg)
				PUT32(buf,Header,Maxmsg);
			if(write(p->fd,buf,n) != n)
				disconnect(d);
			continue;
		}
		qunlock(p);
		if(irq) vionotify(d);
	}
}

static u32int
config(int isin, u16int port, u32int, int sz, VIODev *d)
{
	V9p *p;
	u32int v;
	int i;

	p = d->aux;
	v = 0;
	if(isin)
		for(i=0; i<sz && port+i < sizeof p->config; i++)
			v |= (u32int)p->config[port+i] << (8*i);
	return v;
}

int
mkvio9p(char *arg)
{
	VIODev *d;
	V9p *p;
	char *path;
	int fd, n;

	path = strchr(arg,',');
	if(path == nil || path == arg || path[1] == 0 || path-arg > sizeof p->config-2){
		werrstr("expected tag,service");
		return -1;
	}
	n = path-arg;
	if((fd = open(path+1,ORDWR)) < 0)
		return -1;
	p = emalloc(sizeof *p);
	p->fd = fd;
	PUT16(p->config,0,n);
	memmove(p->config+2,arg,n);
	d = mkviodev(0x1049,0x020000,9,1);
	d->aux = p;
	d->devfeat = 1;	/* mount tag */
	d->io = config;
	d->stop = stop;
	viomodern(d);
	mkvioqueue(d,Nqueue,viowakeup);
	proccreate(replies,d,8192);
	proccreate(requests,d,8192);
	return 0;
}
