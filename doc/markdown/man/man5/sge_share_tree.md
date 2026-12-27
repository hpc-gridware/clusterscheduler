---
title: sge_share_tree
section: 5
header: Reference Manual
footer: __RELEASE__
date: __DATE__
---

# NAME

xxqs_name_sxx_share_tree - xxQS_NAMExx share tree file format

# DESCRIPTION

The share tree defines the long-term resource entitlements of users/projects and of a hierarchy of arbitrary 
groups thereof.

The current share tree can be displayed via the qconf(1) `-sstree` option. The output follows the share tree 
format description. A share tree can be created and an existing can be modified via the `-astree` and `-mstree` 
options to qconf(1). The `-sst` option shows a formatted share tree (tree view). Individual share tree nodes can be
created, modified, deleted, or shown via the `-astnode`, `-dstnode`, `-mstnode`, and `-sstnode` options to qconf(1).

Note, xxQS_NAMExx allows backslashes (\\) be used to escape newline (\\newline) characters. The backslash and the 
newline are replaced with a space (" ") character before any interpretation.

# FORMAT

The format of a share tree file is defined as follows:

-   A new node starts with the attribute *id*, and equal sign and the numeric identification number of the node. 
    Further attributes of that node follow until another id-keyword is encountered.

-   The attribute *type* defines, if a sharetree node references a user (type=0), or a project (type=1)

-   The attribute *childnodes* contains a comma separated list of child nodes to this node, each given by its *id*,
    or NONE.

-   The first node of the file is the root node. The other nodes may follow in any order. The ids must be unique,
    every node except the root must be named in the *childnodes* of exactly one node, and the root in none; a file
    that breaks one of these rules is rejected. qconf(1) `-sstree` lists the nodes depth-first, each node followed
    by its subtree, and numbers them anew from 0.

-   The parameter *name* refers to an arbitrary name for the node or to a corresponding user 
    (see xxqs_name_sxx_user(5)) or project (see xxqs_name_sxx_project(5)) if the node is a leaf node of the share 
    tree. The name for the root node of the tree is "Root" by convention.

-   The parameter *shares* defines the share of the node among the nodes with the same parent node.

-   A user leaf node named 'default' can be defined as a descendant of a xxqs_name_sxx_project(5)) node in the share tree. The 
    default node defines the number of shares for users who are running in the project, but who do not have a user 
    node defined under the project. The default user node is a convenient way of specifying a single node for all users
    which should receive an equal share of the project resources. The default node may be specified by itself or 
    with other xxqs_name_sxx_user(5)) nodes at the same level below a project. A 'default' node outside of any project
    subtree works the same way for jobs without a project: it stands for every user who has no user node of their own
    outside of the project subtrees. A job that requests a project which has no node in the share tree gets no share
    tree tickets, even if its user has a node elsewhere in the tree. All users, whether explicitly specified as a 
    user node or those which map to the 'default' user node must have a corresponding xxqs_name_sxx_user(5)) object defined in 
    order to get shares. Do not configure a xxqs_name_sxx_user(5) object named 'default'.

# NODE PATHS

The qconf(1) options `-astnode`, `-mstnode`, `-dstnode`, `-sstnode` and `-rsstnode` address a node by a path of
node names, *\[/\]node_name\[\[/.\]node_name...\]*. The search starts at the root node, which itself is never
matched by a name; `/` alone names the root node.

-   A *node_name* after `/` names a direct child of the node the path has reached so far.

-   A *node_name* after `.`, or a first *node_name* without a leading separator, names a node at any depth below
    that node.

-   The name `*` matches any node.

Node names need not be unique in the tree, for example a user may appear below several projects. Where a
component fits several nodes, they are tried in tree order - a node before the nodes below it, siblings in the
order of the *childnodes* list of their parent - and the first one with which the rest of the path can be resolved
is taken. A node
that fits a component ends the search for that component on its branch: the nodes below it are not searched for
the same component. For example, in the tree Root - P1 - U1 and Root - P2 - U1, `/P2/U1` names the user node
below P2, `U1` and `.U1` name the one below P1, and `/U1` names no node.

`-astnode` adds the new node below the node that the path without its base name names. The addition is refused
if the full path then names a different node than the new one.

# EXAMPLES

Jobs of projects P1 and P2 get 50 shares, all other jobs get 10 shares.

    id=0
    name=Root
    type=0
    shares=1
    childnodes=1,2,3
    id=1
    name=P1
    type=1
    shares=50
    childnodes=NONE
    id=2
    name=P2
    type=1
    shares=50
    childnodes=NONE
    id=3
    name=default
    type=0
    shares=10
    childnodes=NONE

# SEE ALSO

xxqs_name_sxx_intro(1), qconf(1), xxqs_name_sxx_project(5), xxqs_name_sxx_user(5).

# COPYRIGHT

See xxqs_name_sxx_intro(1) for a full statement of rights and permissions.
