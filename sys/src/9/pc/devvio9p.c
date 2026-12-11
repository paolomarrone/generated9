/* VirtIO 9P. Each mount tag names one full-duplex connection for devmnt. */
#include "u.h"
#include "../port/lib.h"
#include "mem.h"
#include "dat.h"
#include "fns.h"
#include "io.h"
#include "../port/pci.h"
#include "../port/error.h"
#include "../port/virtio10.h"

enum {
	Qroot,
	Qdir,
	Qtag,

	Fmounttag = 1,
	Next = 1,
	Write = 2,
	Ndesc = 128,
	Msize = IOHDRSZ+32768,
	Header = BIT32SZ+BIT8SZ+BIT16SZ,
};

typedef struct Ring Ring;
typedef struct Share Share;

/* Each even descriptor holds a request, the following one its reply.
 * The ring headers are four bytes even where sizeof(Vring) is eight. */
struct Ring {
	Vdesc desc[Ndesc];
	u16int availflags, availidx;
	u16int head[Ndesc];
	u16int usedevent, pad[3];	/* align done on an eight-byte boundary */
	u16int usedflags, usedidx;
	Vused done[Ndesc];
	u16int availevent;
};

struct Share {
	Lock;
	Share *next;
	Pcidev *pci;
	char tag[256];
	Vio cfg, notify, isr;
	u32int mult, offset, nnotify;

	QLock use;
	int active;
	Ring *ring;
	u16int used;
	Block *buf[Ndesc];
	int busy;

	QLock writer;
	Rendez space;
	Queue *replies;
};

static Share *shares;

/* A writer may be waiting for either a descriptor or room for replies. */
static void
kick(void *arg)
{
	Share *s = arg;

	wakeup(&s->space);
}

static void
interrupt(Ureg*, void *arg)
{
	Share *s;
	Ring *q;
	Vused e;
	Block *b;
	int i;

	s = arg;
	if((vin8(&s->isr, 0) & 1) == 0)
		return;
	ilock(s);
	q = s->ring;
	while(s->active && s->used != q->usedidx){
		coherence();
		e = q->done[s->used++ % Ndesc];
		if(e.id >= Ndesc || (e.id&1) || s->buf[e.id] == nil){
			qhangup(s->replies, Eio);
			break;
		}
		i = e.id;
		freeb(s->buf[i]);
		b = s->buf[i+1];
		s->buf[i] = s->buf[i+1] = nil;
		s->busy--;
		if(e.len == 0){	/* flushed request */
			freeb(b);
			continue;
		}
		if(e.len < Header || e.len > Msize || GBIT32(b->rp) != e.len){
			freeb(b);
			qhangup(s->replies, Eio);
			break;
		}
		b->wp += e.len;
		qpassnolim(s->replies, b);
	}
	iunlock(s);
	kick(s);
}

static void
readtag(Share *s)
{
	Pcidev *p;
	Share *t;
	Vio dev;
	int cap, len, n, i;

	p = s->pci;
	cap = viopcicap(p, 4);
	if(cap < 0 || (len = pcicfgr32(p, cap+12)) < 3)
		error("missing mount tag");
	if(len > sizeof s->tag + 1)
		len = sizeof s->tag + 1;
	if(virtiomapregs(p, cap, len, &dev) == nil)
		error("cannot map mount tag");
	n = vin16(&dev, 0);
	if(n <= 0 || n >= sizeof s->tag || n+2 > len){
		virtiounmap(&dev, len);
		error("bad mount tag length");
	}
	for(i=0; i<n; i++)
		s->tag[i] = vin8(&dev, 2+i);
	virtiounmap(&dev, len);
	if(strlen(s->tag) != n || strcmp(s->tag, ".") == 0 || strcmp(s->tag, "..") == 0)
		error(Efilename);
	validname(s->tag, 0);
	for(t=shares; t!=nil; t=t->next)
		if(strcmp(s->tag, t->tag) == 0)
			error("duplicate mount tag");
}

static void
probe(Pcidev *p)
{
	Share *s;
	int cap, len;

	s = smalloc(sizeof *s);
	s->pci = p;
	pcienable(p);
	if(waserror()){
		qfree(s->replies);
		free(s->ring);
		free(s);
		pcidisable(p);
		nexterror();
	}
	readtag(s);
	s->ring = mallocalign(sizeof(Ring), 16, 0, 0);
	s->replies = qopen(Msize*Ndesc/2, 0, kick, s);
	if(s->ring == nil || s->replies == nil)
		error(Enomem);
	if(virtiomapregs(p, viopcicap(p, 1), Vconf_sz, &s->cfg) == nil)
		error("missing common configuration");
	if(waserror()){
		virtiounmap(&s->cfg, Vconf_sz);
		nexterror();
	}
	if(virtiomapregs(p, viopcicap(p, 3), 1, &s->isr) == nil)
		error("missing interrupt register");
	if(waserror()){
		virtiounmap(&s->isr, 1);
		nexterror();
	}
	cap = viopcicap(p, 2);
	if(cap < 0 || (len = pcicfgr32(p, cap+12)) < 2
	|| virtiomapregs(p, cap, len, &s->notify) == nil)
		error("missing notification register");
	s->nnotify = len;
	s->mult = pcicfgr32(p, cap+16);
	intrenable(p->intl, interrupt, s, p->tbdf, "vio9p");
	s->next = shares;
	shares = s;
	poperror();
	poperror();
	poperror();
}

static void
vio9pinit(void)
{
	Pcidev *p;

	for(p=nil; (p=pcimatch(p, 0x1af4, 0x1049))!=nil;){
		if(waserror()){
			print("vio9p: %T: %s\n", p->tbdf, up->errstr);
			continue;
		}
		probe(p);
		poperror();
	}
}

static void
reset(Share *s)
{
	pciclrbme(s->pci);
	vout8(&s->cfg, Vconf_status, 0);
	while(vin8(&s->cfg, Vconf_status) != 0)
		delay(1);
}

static void
vio9pshutdown(void)
{
	Share *s;

	for(s=shares; s!=nil; s=s->next)
		if(s->active)
			reset(s);
}

static void
start(Share *s)
{
	Vio *cfg;
	Ring *q;
	uvlong off;
	int i;

	reset(s);
	cfg = &s->cfg;
	vout8(cfg, Vconf_status, Sacknowledge|Sdriver);
	vout32(cfg, Vconf_devfeatsel, 1);
	if((vin32(cfg, Vconf_devfeat) & Fversion1) == 0)
		error("vio9p requires VirtIO 1.0");
	vout32(cfg, Vconf_drvfeatsel, 1);
	vout32(cfg, Vconf_drvfeat, Fversion1);
	vout32(cfg, Vconf_devfeatsel, 0);
	if((vin32(cfg, Vconf_devfeat) & Fmounttag) == 0)
		error("vio9p requires a mount tag");
	vout32(cfg, Vconf_drvfeatsel, 0);
	vout32(cfg, Vconf_drvfeat, Fmounttag);
	vout8(cfg, Vconf_status, Sacknowledge|Sdriver|Sfeaturesok);
	if((vin8(cfg, Vconf_status)&Sfeaturesok) == 0)
		error("vio9p rejected features");
	vout16(cfg, Vconf_queuesel, 0);
	if(vin16(cfg, Vconf_queuesize) < Ndesc)
		error("vio9p queue too small");
	off = (uvlong)s->mult * vin16(cfg, Vconf_queuenotifyoff);
	if(off+2 > s->nnotify)
		error("vio9p invalid notification offset");
	s->offset = off;
	q = s->ring;
	memset(q, 0, sizeof *q);
	for(i=0; i<Ndesc; i+=2){
		q->desc[i].flags = Next;
		q->desc[i].next = i+1;
		q->desc[i+1].flags = Write;
		q->desc[i+1].len = Msize;
	}
	s->used = 0;
	vout16(cfg, Vconf_queuesize, Ndesc);
	vout64(cfg, Vconf_queuedesc, PADDR(q->desc));
	vout64(cfg, Vconf_queueavail, PADDR(&q->availflags));
	vout64(cfg, Vconf_queueused, PADDR(&q->usedflags));
	vout16(cfg, Vconf_queueenable, 1);
	if(vin16(cfg, Vconf_queueenable) == 0)
		error("vio9p queue disabled");
	qreopen(s->replies);
	pcisetbme(s->pci);
	ilock(s);
	s->active = 1;
	iunlock(s);
	coherence();
	vout8(cfg, Vconf_status, Sacknowledge|Sdriver|Sfeaturesok|Sdriverok);
}

static Chan*
vio9pattach(char *spec)
{
	if(shares == nil)
		error(Enodev);
	return devattach('9', spec);
}

static Share*
share(int i)
{
	Share *s;

	for(s=shares; s!=nil && i>0; s=s->next)
		i--;
	return s;
}

static int
vio9pgen(Chan *c, char*, Dirtab*, int, int i, Dir *d)
{
	Share *s;

	if(i == DEVDOTDOT){
		devdir(c, (Qid){Qroot, 0, QTDIR}, "#9", 0, eve, 0555, d);
		return 1;
	}
	if(c->qid.path == Qroot){
		if(i != 0)
			return -1;
		devdir(c, (Qid){Qdir, 0, QTDIR}, "virtio9p", 0, eve, 0555, d);
		return 1;
	}
	if((s = share(i)) == nil)
		return -1;
	devdir(c, (Qid){Qtag+i, 0, QTEXCL}, s->tag, 0, eve, 0600, d);
	return 1;
}

static Walkqid*
vio9pwalk(Chan *c, Chan *nc, char **name, int nname)
{
	return devwalk(c, nc, name, nname, nil, 0, vio9pgen);
}

static int
vio9pstat(Chan *c, uchar *p, int n)
{
	return devstat(c, p, n, nil, 0, vio9pgen);
}

static Chan*
vio9popen(Chan *c, int omode)
{
	Share *s;

	if(c->qid.type & QTDIR)
		return devopen(c, omode, nil, 0, vio9pgen);
	if(openmode(omode) != ORDWR)
		error(Eperm);
	s = share(c->qid.path-Qtag);
	eqlock(&s->use);
	if(waserror()){
		qunlock(&s->use);
		nexterror();
	}
	if(s->active)
		error(Einuse);
	devopen(c, omode, nil, 0, vio9pgen);
	start(s);
	c->aux = s;
	c->iounit = Msize;
	qunlock(&s->use);
	poperror();
	return c;
}

static void
vio9pclose(Chan *c)
{
	Share *s;
	int i;

	if((s = c->aux) == nil)
		return;
	qlock(&s->use);
	ilock(s);
	s->active = 0;
	iunlock(s);
	/* A descriptor remains owned by the device until reset completes. */
	reset(s);
	qclose(s->replies);
	for(i=0; i<Ndesc; i++){
		freeb(s->buf[i]);
		s->buf[i] = nil;
	}
	s->busy = 0;
	qunlock(&s->use);
}

static long
vio9pread(Chan *c, void *a, long n, vlong)
{
	Share *s;

	if(c->qid.type & QTDIR)
		return devdirread(c, a, n, nil, 0, vio9pgen);
	s = c->aux;
	return qread(s->replies, a, n);
}

static Block*
vio9pbread(Chan *c, long n, ulong off)
{
	Share *s;

	if(c->qid.type & QTDIR)
		return devbread(c, n, off);
	s = c->aux;
	return qbread(s->replies, n);
}

static int
space(void *arg)
{
	Share *s = arg;

	return qisclosed(s->replies) || (s->busy < Ndesc/2 && !qfull(s->replies));
}

static long
vio9pbwrite(Chan *c, Block *b, ulong)
{
	Share *s;
	Block *reply;
	Ring *q;
	Vdesc *d;
	int i, n;

	if(waserror()){
		freeb(b);
		nexterror();
	}
	n = BLEN(b);
	if(n < Header || n > Msize || GBIT32(b->rp) != n)
		error(Ebadarg);
	s = c->aux;
	eqlock(&s->writer);
	if(waserror()){
		qunlock(&s->writer);
		nexterror();
	}
	while(!space(s))
		sleep(&s->space, space, s);
	reply = allocb(Msize);
	q = s->ring;
	ilock(s);
	if(qisclosed(s->replies)){
		iunlock(s);
		freeb(reply);
		error(Ehungup);
	}
	for(i=0; s->buf[i]!=nil; i+=2)
		;
	s->buf[i] = b;
	s->buf[i+1] = reply;
	s->busy++;
	d = &q->desc[i];
	d[0].addr = PADDR(b->rp);
	d[0].len = n;
	d[1].addr = PADDR(reply->wp);
	q->head[q->availidx % Ndesc] = i;
	coherence();
	q->availidx++;
	coherence();
	iunlock(s);
	vout16(&s->notify, s->offset, 0);
	qunlock(&s->writer);
	poperror();
	poperror();
	return n;
}

static long
vio9pwrite(Chan *c, void *a, long n, vlong)
{
	Block *b;

	if(n < Header || n > Msize)
		error(Ebadarg);
	b = allocb(n);
	if(waserror()){
		freeb(b);
		nexterror();
	}
	memmove(b->wp, a, n);
	b->wp += n;
	poperror();
	return vio9pbwrite(c, b, 0);
}

Dev vio9pdevtab = {
	'9',
	"vio9p",
	devreset,
	vio9pinit,
	vio9pshutdown,
	vio9pattach,
	vio9pwalk,
	vio9pstat,
	vio9popen,
	devcreate,
	vio9pclose,
	vio9pread,
	vio9pbread,
	vio9pwrite,
	vio9pbwrite,
	devremove,
	devwstat,
};
