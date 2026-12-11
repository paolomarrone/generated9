#include "cowfs.h"

typedef struct Handle Handle;
struct Handle {
	Node *n;
	int fd;		/* pins the original until the node has private data */
	Node **list;
	int nlist;
};

Node *root;
char *user;
static char Eperm[] = "permission denied";

static int
valid(char *s)
{
	if(*s == 0 || strcmp(s, ".") == 0 || strcmp(s, "..") == 0)
		return 0;
	for(; *s; s++)
		if((uchar)*s < ' ' || *s == '/' || *s == 0x7f)
			return 0;
	return 1;
}

static Handle*
handle(Node *n)
{
	Handle *h;

	h = emalloc9p(sizeof *h);
	h->n = hold(n);
	h->fd = -1;
	return h;
}

static void
clearlist(Handle *h)
{
	while(h->nlist > 0)
		drop(h->list[--h->nlist]);
	free(h->list);
	h->list = nil;
}

static void
fsclunk(Fid *f)
{
	Handle *h;

	if((h = f->aux) == nil)
		return;
	if(f->omode != -1){
		h->n->opens--;
		if((f->omode & ORCLOSE) && h->n->parent != nil)
			unlinknode(h->n);
	}
	if(h->fd >= 0)
		close(h->fd);
	clearlist(h);
	drop(h->n);
	free(h);
}

static void
fsattach(Req *r)
{
	if(strcmp(r->fid->uid, user) != 0 || r->ifcall.aname[0] != 0){
		respond(r, Eperm);
		return;
	}
	r->fid->aux = handle(root);
	r->ofcall.qid = r->fid->qid = nodeqid(root);
	respond(r, nil);
}

static void
fswalk(Req *r)
{
	Handle *h;
	Node *n;
	char *name;
	int i;

	h = r->fid->aux;
	n = h->n;
	for(i = 0; i < r->ifcall.nwname; i++){
		if(!(n->d.mode & DMDIR)){
			respond(r, "not a directory");
			return;
		}
		if(!(n->d.mode & 0100)){
			respond(r, Eperm);
			return;
		}
		name = r->ifcall.wname[i];
		if(strcmp(name, "..") == 0){
			if(n != root && (n = n->parent) == nil){
				respond(r, "directory was removed");
				return;
			}
		}else{
			if(!valid(name)){
				respond(r, "bad file name");
				return;
			}
			if((n = lookup(n, name)) == nil){
				responderror(r);
				return;
			}
		}
		r->ofcall.wqid[r->ofcall.nwqid++] = nodeqid(n);
	}
	if(r->newfid != r->fid)
		r->newfid->aux = handle(n);
	else{
		hold(n);
		drop(h->n);
		h->n = n;
	}
	respond(r, nil);
}

static void
fsopen(Req *r)
{
	static int perm[] = {0400, 0200, 0600, 0100};
	Handle *h;
	Node *n;
	int mode, p;

	h = r->fid->aux;
	n = h->n;
	mode = r->ifcall.mode;
	if(refresh(n, -1) < 0)
		goto Bad;
	p = perm[mode & 3];
	if(mode & OTRUNC)
		p |= 0200;
	if((n->d.mode & p) != p || ((mode & ORCLOSE) &&
	   (n->parent == nil || !(n->parent->d.mode & 0200)))){
		respond(r, Eperm);
		return;
	}
	if((n->d.mode & DMEXCL) && n->opens != 0){
		respond(r, "exclusive use");
		return;
	}
	if((mode & OTRUNC) && !(n->d.mode & DMAPPEND)){
		if(resize(n, -1, 0) < 0)
			goto Bad;
		touch(n);
	}else if(n->base != nil && !(n->d.mode & DMDIR)){
		h->fd = sourcefd(n, (mode & 3) == OEXEC ? OEXEC : OREAD);
		if(h->fd < 0)
			goto Bad;
	}
	n->opens++;
	r->ofcall.qid = nodeqid(n);
	respond(r, nil);
	return;
Bad:
	responderror(r);
}

static void
fscreate(Req *r)
{
	Handle *h;
	Node *p, *n;
	Dir d;
	char *name;
	ulong mask, mode;

	h = r->fid->aux;
	p = h->n;
	name = r->ifcall.name;
	mode = r->ifcall.perm;
	if(!valid(name)){
		respond(r, "bad file name");
		return;
	}
	if((mode & ~(DMDIR|DMAPPEND|DMEXCL|DMTMP|0777)) ||
	   ((mode & DMDIR) && (r->ifcall.mode & ~ORCLOSE) != OREAD)){
		respond(r, "bad mode");
		return;
	}
	if(!(p->d.mode & 0200)){
		respond(r, Eperm);
		return;
	}
	if(vacant(p, name) < 0){
		responderror(r);
		return;
	}
	memset(&d, 0, sizeof d);
	mask = mode & DMDIR ? 0777 : 0666;
	d.mode = mode & (p->d.mode | ~mask);
	d.qid.type = d.mode >> 24;
	d.atime = d.mtime = time(nil);
	n = newnode(name, nil, &d);
	n->local = 1;
	namenode(p, n, name);
	touch(p);
	h->n = n;
	drop(p);
	n->opens++;
	r->ofcall.qid = nodeqid(n);
	respond(r, nil);
}

static int
dirgen(int i, Dir *d, void *aux)
{
	Handle *h = aux;

	if(i >= h->nlist)
		return -1;
	nodestat(h->list[i], d);
	return 0;
}

static void
fsread(Req *r)
{
	Handle *h;
	Node *n;
	int k;

	h = r->fid->aux;
	n = h->n;
	if(n->d.mode & DMDIR){
		if(r->ifcall.offset == 0){
			clearlist(h);
			if((k = children(n, &h->list)) < 0)
				goto Bad;
			h->nlist = k;
		}
		dirread9p(r, dirgen, h);
	}else if(n->base == nil)
		readbuf(r, n->data, n->d.length);
	else{
		k = pread(h->fd, r->ofcall.data, r->ifcall.count, r->ifcall.offset);
		if(k < 0)
			goto Bad;
		r->ofcall.count = k;
	}
	if(n->local)
		n->d.atime = time(nil);
	respond(r, nil);
	return;
Bad:
	responderror(r);
}

static void
fswrite(Req *r)
{
	Handle *h;
	Node *n;
	vlong off, end;
	long count;

	h = r->fid->aux;
	n = h->n;
	count = r->ifcall.count;
	if(count != 0){
		if(prepare(n, h->fd) < 0)
			goto Bad;
		off = n->d.mode & DMAPPEND ? n->d.length : r->ifcall.offset;
		if(off < 0 || off > Maxfile-count){
			respond(r, "private file too large");
			return;
		}
		end = off + count;
		if(resize(n, h->fd, end > n->d.length ? end : n->d.length) < 0)
			goto Bad;
		memmove(n->data+off, r->ifcall.data, count);
		touch(n);
	}
	r->ofcall.count = count;
	respond(r, nil);
	return;
Bad:
	responderror(r);
}

static void
fsremove(Req *r)
{
	Handle *h = r->fid->aux;

	if(unlinknode(h->n) < 0)
		responderror(r);
	else
		respond(r, nil);
}

static void
fsstat(Req *r)
{
	Handle *h = r->fid->aux;

	if(refresh(h->n, h->fd) < 0){
		responderror(r);
		return;
	}
	nodestat(h->n, &r->d);
	respond(r, nil);
}

static void
fswstat(Req *r)
{
	Handle *h;
	Node *n, *p;
	Dir *d;
	int rename, length, mode, mtime;

	h = r->fid->aux;
	n = h->n;
	d = &r->d;
	if(prepare(n, h->fd) < 0)
		goto Bad;
	p = n->parent;
	if((d->atime != ~0UL && d->atime != n->d.atime) ||
	   (d->uid[0] && strcmp(d->uid, user) != 0) ||
	   (d->gid[0] && strcmp(d->gid, user) != 0) || d->muid[0]){
		respond(r, Eperm);
		return;
	}
	rename = d->name[0] && strcmp(d->name, n->name) != 0;
	length = d->length != ~0ULL && d->length != n->d.length;
	mode = d->mode != ~0UL && d->mode != n->d.mode;
	mtime = d->mtime != ~0UL && d->mtime != n->d.mtime;
	if(!rename && !length && !mode && !mtime){
		respond(r, nil);
		return;
	}
	if(rename){
		if(!valid(d->name) || p == nil || !(p->d.mode & 0200)){
			respond(r, Eperm);
			return;
		}
		if(vacant(p, d->name) < 0)
			goto Bad;
		if(n->parent != p){
			respond(r, "source file replaced");
			return;
		}
	}
	if(length && ((n->d.mode & (DMDIR|DMAPPEND)) || !(n->d.mode & 0200))){
		respond(r, Eperm);
		return;
	}
	if(mode && (d->mode & DMEXCL) && n->opens > 1){
		respond(r, "exclusive use");
		return;
	}
	if(!(n->d.mode & DMDIR) && (length || n->base != nil))
		if(resize(n, h->fd, length ? d->length : n->d.length) < 0)
			goto Bad;
	if(rename)
		namenode(p, n, d->name);
	if(p != nil)
		touch(p);
	n->local = 1;
	n->d.qid.vers++;
	if(mode){
		n->d.mode = d->mode;
		n->d.qid.type = d->mode >> 24;
	}
	if(mtime || length)
		n->d.atime = time(nil);
	if(d->mtime != ~0UL)
		n->d.mtime = d->mtime;
	else if(length)
		n->d.mtime = n->d.atime;
	respond(r, nil);
	return;
Bad:
	responderror(r);
}

static Srv fs = {
	.attach = fsattach,
	.walk = fswalk,
	.open = fsopen,
	.create = fscreate,
	.read = fsread,
	.write = fswrite,
	.remove = fsremove,
	.stat = fsstat,
	.wstat = fswstat,
	.destroyfid = fsclunk,
};

void
main(int argc, char **argv)
{
	Dir *d;
	int stdio;

	stdio = 0;
	ARGBEGIN{
	case 'i':
		stdio = 1;
		break;
	default:
		goto Usage;
	}ARGEND
	if(argc != 1){
	Usage:
		fprint(2, "usage: cowfs [-i] directory\n");
		exits("usage");
	}
	if((d = dirstat(argv[0])) == nil)
		sysfatal("stat %s: %r", argv[0]);
	if(!(d->mode & DMDIR))
		sysfatal("%s is not a directory", argv[0]);
	user = getuser();
	root = newnode("/", estrdup9p(argv[0]), d);
	free(d);
	if(stdio){
		fs.infd = 0;
		fs.outfd = 1;
		srv(&fs);
	}else
		postmountsrv(&fs, nil, argv[0], MREPL|MCREATE);
	exits(nil);
}
