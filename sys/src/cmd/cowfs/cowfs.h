#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <thread.h>
#include <9p.h>
#include <avl.h>

enum { Maxfile = 0x7fffffff };

typedef struct Node Node;

struct Node {
	int ref;	/* one per directory entry, fid and directory reader */
	int opens;
	Node *parent;
	Avltree child;
	char *name;
	char *base;	/* source path, independent of renames in the view */
	Dir d;		/* scalar fields from the source; qid.path identifies it */
	uvlong id;	/* qid.path in the view */
	int local;
	uchar *data;
};

extern Node *root;
extern char *user;

Node *newnode(char*, char*, Dir*);
Node *hold(Node*);
void drop(Node*);
Node *lookup(Node*, char*);
int children(Node*, Node***);
int vacant(Node*, char*);
void namenode(Node*, Node*, char*);
int unlinknode(Node*);
void touch(Node*);
Qid nodeqid(Node*);
void nodestat(Node*, Dir*);
int sourcefd(Node*, int);
int refresh(Node*, int);
int prepare(Node*, int);
int resize(Node*, int, vlong);
