#include "cowfs.h"

typedef struct Entry Entry;
struct Entry {
	Avl;
	char *name;
	Node *node;	/* nil hides this name in the source */
	int seen;
};

static uvlong lastid;

static int
entrycmp(Avl *a, Avl *b)
{
	return strcmp(((Entry*)a)->name, ((Entry*)b)->name);
}

/* The strings in a source Dir belong to its stat buffer. */
static void
setdir(Node *n, Dir *d)
{
	n->d = *d;
	n->d.name = n->d.uid = n->d.gid = n->d.muid = nil;
}

Node*
newnode(char *name, char *base, Dir *d)
{
	Node *n;

	n = emalloc9p(sizeof *n);
	avlinit(&n->child, entrycmp);
	n->ref = 1;
	n->id = ++lastid;
	n->name = estrdup9p(name);
	n->base = base;
	setdir(n, d);
	return n;
}

Node*
hold(Node *n)
{
	n->ref++;
	return n;
}

static void
forget(Node *p, Entry *e)
{
	avldelete(&p->child, e);
	if(e->node != nil){
		e->node->parent = nil;
		drop(e->node);
	}
	free(e->name);
	free(e);
}

void
drop(Node *n)
{
	Entry *e;

	if(n == nil || --n->ref != 0)
		return;
	while((e = (Entry*)avlmin(&n->child)) != nil)
		forget(n, e);
	free(n->base);
	free(n->name);
	free(n->data);
	free(n);
}

static Entry*
entry(Node *p, char *name)
{
	Entry key;

	key.name = name;
	return (Entry*)avllookup(&p->child, &key, 0);
}

/* The entry takes one reference. Replacing it leaves open fids alive. */
static Entry*
replace(Node *p, char *name, Node *n)
{
	Entry *e;

	if((e = entry(p, name)) == nil){
		e = emalloc9p(sizeof *e);
		e->name = estrdup9p(name);
		avlinsert(&p->child, e);
	}
	if(n == nil && p->base == nil){
		forget(p, e);
		return nil;
	}
	if(e->node != nil){
		e->node->parent = nil;
		drop(e->node);
	}
	e->node = n;
	if(n != nil)
		n->parent = p;
	return e;
}

/* Install the node at name, leaving a whiteout at its old name on rename. */
void
namenode(Node *p, Node *n, char *name)
{
	hold(n);
	if(n->parent != nil){
		replace(n->parent, n->name, nil);
		free(n->name);
		n->name = estrdup9p(name);
	}
	replace(p, n->name, n);
}

static int
same(Node *n, Dir *d)
{
	return n->d.type == d->type && n->d.dev == d->dev
		&& n->d.qid.path == d->qid.path && ((n->d.mode ^ d->mode) & DMDIR) == 0;
}

static Dir*
sourcestat(Node *n, int fd)
{
	Dir *d;

	d = fd >= 0 ? dirfstat(fd) : dirstat(n->base);
	if(d != nil && !same(n, d)){
		free(d);
		werrstr("source file replaced");
		return nil;
	}
	return d;
}

static char*
basepath(Node *p, char *name)
{
	char *s;

	if((s = smprint("%s/%s", p->base, name)) == nil)
		sysfatal("smprint: %r");
	return s;
}

static Entry*
source(Node *p, char *name, Entry *e, Dir *d)
{
	Node *n;

	if(e != nil && (n = e->node) != nil && same(n, d)){
		setdir(n, d);
		return e;
	}
	n = newnode(name, basepath(p, name), d);
	return replace(p, name, n);
}

Node*
lookup(Node *p, char *name)
{
	Entry *e;
	Node *n;
	Dir *d;
	char *path;

	e = entry(p, name);
	if(e != nil && e->node != nil && e->node->local)
		return e->node;
	if(p->base == nil || (e != nil && e->node == nil)){
		werrstr("file does not exist");
		return nil;
	}
	if((d = sourcestat(p, -1)) == nil)
		return nil;
	free(d);
	path = basepath(p, name);
	d = dirstat(path);
	free(path);
	if(d == nil)
		return nil;
	n = source(p, name, e, d)->node;
	free(d);
	return n;
}

int
sourcefd(Node *n, int mode)
{
	int fd;
	Dir *d;

	if((fd = open(n->base, mode)) < 0)
		return -1;
	if((d = sourcestat(n, fd)) == nil){
		close(fd);
		return -1;
	}
	free(d);
	return fd;
}

/* Reconcile untouched names. A private entry, including a removal, wins. */
static int
scan(Node *p)
{
	Entry *e, *next;
	Dir *d;
	int fd, i, nr;

	if(p->base == nil)
		return 0;
	if((fd = sourcefd(p, OREAD)) < 0)
		return -1;
	for(e = (Entry*)avlmin(&p->child); e != nil; e = (Entry*)avlnext(e))
		e->seen = 0;
	while((nr = dirread(fd, &d)) > 0){
		for(i = 0; i < nr; i++){
			e = entry(p, d[i].name);
			if(e == nil || (!e->seen && e->node != nil && !e->node->local))
				e = source(p, d[i].name, e, &d[i]);
			e->seen = 1;
		}
		free(d);
	}
	close(fd);
	if(nr < 0)
		return -1;
	for(e = (Entry*)avlmin(&p->child); e != nil; e = next){
		next = (Entry*)avlnext(e);
		if(!e->seen && e->node != nil && !e->node->local)
			forget(p, e);
	}
	return 0;
}

/* A directory read holds its entries until the next rewind or clunk. */
int
children(Node *p, Node ***list)
{
	Entry *e;
	int nr;

	if(scan(p) < 0)
		return -1;
	nr = 0;
	for(e = (Entry*)avlmin(&p->child); e != nil; e = (Entry*)avlnext(e)){
		if(e->node == nil)
			continue;
		if(nr % 32 == 0)
			*list = erealloc9p(*list, (nr+32) * sizeof(Node*));
		(*list)[nr++] = hold(e->node);
	}
	return nr;
}

int
vacant(Node *p, char *name)
{
	Entry *e;

	if(p != root && p->parent == nil){
		werrstr("directory was removed");
		return -1;
	}
	if(scan(p) < 0)
		return -1;
	e = entry(p, name);
	if(e != nil && e->node != nil){
		werrstr("file already exists");
		return -1;
	}
	return 0;
}

void
touch(Node *n)
{
	n->local = 1;
	n->d.atime = n->d.mtime = time(nil);
	n->d.qid.vers++;
}

int
unlinknode(Node *n)
{
	Entry *e;
	Node *p;

	p = n->parent;
	if(p == nil || !(p->d.mode & 0200)){
		werrstr("permission denied");
		return -1;
	}
	if(refresh(n, -1) < 0)
		return -1;
	if(n->d.mode & DMDIR){
		if(scan(n) < 0)
			return -1;
		for(e = (Entry*)avlmin(&n->child); e != nil; e = (Entry*)avlnext(e))
			if(e->node != nil){
				werrstr("directory not empty");
				return -1;
			}
	}
	replace(p, n->name, nil);
	touch(p);
	return 0;
}

Qid
nodeqid(Node *n)
{
	Qid q;

	q = n->d.qid;
	q.path = n->id;
	return q;
}

void
nodestat(Node *n, Dir *d)
{
	*d = n->d;
	d->qid = nodeqid(n);
	d->name = estrdup9p(n->name);
	d->uid = estrdup9p(user);
	d->gid = estrdup9p(user);
	d->muid = estrdup9p(user);
}

int
refresh(Node *n, int fd)
{
	Dir *d;

	if(n->local)
		return 0;
	if((d = sourcestat(n, fd)) == nil)
		return -1;
	setdir(n, d);
	free(d);
	return 0;
}

/* An open descriptor can outlive its name in the source directory. */
int
prepare(Node *n, int fd)
{
	Dir *d;

	if(refresh(n, fd) < 0)
		return -1;
	if(n->local || fd < 0 || n->parent == nil)
		return 0;
	if((d = sourcestat(n, -1)) != nil){
		free(d);
		return 0;
	}
	return scan(n->parent);
}

static int
copydata(Node *n, int fd, uchar *b, long len)
{
	Dir *d;
	int src;
	long off, k;

	src = fd;
	if(src < 0 && (src = sourcefd(n, OREAD)) < 0)
		return -1;
	for(off = 0; off < len; off += k){
		k = pread(src, b+off, len-off, off);
		if(k <= 0){
			if(k == 0)
				werrstr("source file shortened");
			break;
		}
	}
	d = off == len ? sourcestat(n, src) : nil;
	if(src != fd)
		close(src);
	if(d == nil)
		return -1;
	if(d->length != n->d.length || d->qid.vers != n->d.qid.vers || d->mtime != n->d.mtime){
		free(d);
		werrstr("source file changed during copy");
		return -1;
	}
	free(d);
	return 0;
}

/* Publish private data only after the allocation and copy succeed. */
int
resize(Node *n, int fd, vlong size)
{
	uchar *b;
	long keep, cap;

	if(size < 0 || size > Maxfile){
		werrstr("private file too large");
		return -1;
	}
	keep = n->d.length < size ? n->d.length : size;
	b = n->data;
	if(size == 0){
		free(b);
		b = nil;
	}else if(b == nil || msize(b) < size){
		cap = size;
		if(b != nil && msize(b) <= Maxfile/2 && 2*msize(b) > cap)
			cap = 2*msize(b);
		if((b = realloc(b, cap)) == nil)
			return -1;
	}
	if(n->base != nil && keep != 0 && copydata(n, fd, b, keep) < 0){
		free(b);
		return -1;
	}
	if(size > keep)
		memset(b+keep, 0, size-keep);
	free(n->base);
	n->base = nil;
	n->data = b;
	n->d.length = size;
	n->local = 1;
	return 0;
}
