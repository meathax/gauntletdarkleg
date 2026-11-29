/* Animation trees: creating, linking and freeing tree nodes. */
#include "gdl_fp.h"
#include "anim.h"
#include "os/gdl_os.h"
#include "libc/gdl_libc.h"

/* 0x8006D35C
 * Set up a pool node from its definition: create its MBNode below the
 * parent's (an object found by name in the model set, or an empty group
 * node that is hidden unless the definition is an object-swap node), apply
 * the definition's MBNode flags, take the per-kind animation data from the
 * data bases (bases[0] texture animations, [1] key-frame tracks, [2] object
 * swaps; a negative offset means none) and put the rest offset into the
 * MBNode matrix.  The definition must not be null (its flags are read
 * first). */
void AtreeNodeInit(gaddr node_addr, gaddr parent, gaddr name, const uint32_t *bases, const AtreeNodeDef *def, uint32_t model_set)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    AtreeNode *node = GPTR(AtreeNode, node_addr);
    uint32_t parent_mb;
    int32_t kind;

    if (!(def->flags & 1) && *GPTR(int8_t, name) != 0) {
        uint32_t object = gdl_call_i4(FN_MBOX_FIND_OBJECT, name, model_set, model_set, 1);
        parent_mb = parent != 0 ? GPTR(AtreeNode, parent)->mbnode : 0;
        node->mbnode = gdl_call_i4(FN_MB_NEW_OBJECT_NODE, object, 0, parent_mb, 0);
    } else {
        gaddr mb;
        parent_mb = parent != 0 ? GPTR(AtreeNode, parent)->mbnode : 0;
        mb = gdl_call_i4(FN_MB_NEW_GROUP_NODE, 0, 0, parent_mb, 0);
        node->mbnode = mb;
        if (def == 0 || def->kind != 2)
            gdl_call_i4(FN_MB_NODE_SET_FLAGS, mb, 1, 0, 0);
    }
    if (node->mbnode == 0)
        gdl_call_i4(FN_FATAL_ERROR, STR_ATREE_NODE_INIT_FAILED, 0, 0, 0);
    gdl_call_i4(FN_MB_NODE_SET_FLAGS, node->mbnode, def->mb_flags, 0, 0);
    if (def == 0) {
        /* not reachable: def was read above */
        node->kind = 0;
        node->data = 0;
        node->offset[0] = 0.0f;
        node->offset[1] = 0.0f;
        node->offset[2] = 0.0f;
    } else {
        node->kind = def->kind;
        kind = def->kind;
        if (kind == 2) {
            node->data = def->data_offset < 0 ? 0 : bases[2] + (uint32_t)def->data_offset;
            AtreeNodeSetSwapData((uint32_t *)&node->pose, node->data);
        } else if (kind == 1) {
            node->data = def->data_offset < 0 ? 0 : bases[1] + (uint32_t)def->data_offset;
            AtreePoseInit(&node->pose, node->data);
        } else if (kind == 3) {
            node->data = bases[0] + (uint32_t)def->data_offset;
            AtreeNodeSetTexData((uint32_t *)&node->pose, node->data);
        } else {
            node->data = 0;
            OsMemset(&node->pose, 0, 0xA0);
        }
        node->offset[0] = def->offset[0];
        node->offset[1] = def->offset[1];
        node->offset[2] = def->offset[2];
    }
    GPTR(MBNode, node->mbnode)->matrix[9] = node->offset[0];
    GPTR(MBNode, node->mbnode)->matrix[10] = node->offset[1];
    GPTR(MBNode, node->mbnode)->matrix[11] = node->offset[2];
    node->parent = parent;
    node->child = 0;
    node->sibling = 0;
}

/* 0x8006D710
 * Take a pool node, set it up from its definition and attach it below
 * parent (or to the root list).  Returns the node, 0 when the pool is
 * full. */
gaddr AtreeNewNode(gaddr parent, gaddr list, gaddr name, const uint32_t *bases, const AtreeNodeDef *def, uint32_t model_set)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr node = AtreeAddNode();

    if (node != 0) {
        AtreeNodeInit(node, parent, name, bases, def, model_set);
        AtreeNodeLink(node, parent, list);
    }
    return node;
}

/* 0x8006DE64
 * Free a node list and everything below it: each MBNode is removed from
 * the scene and the pool entry marked free. */
void AtreeFreeNodes(gaddr node_addr)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    for (; node_addr != 0; node_addr = GPTR(AtreeNode, node_addr)->sibling) {
        AtreeNode *node = GPTR(AtreeNode, node_addr);
        if (node->child != 0)
            AtreeFreeNodes(node->child);
        if (node->mbnode != 0) {
            gdl_call_i4(FN_MB_REMOVE_NODE, node->mbnode, 0, 0, 0);
            node->mbnode = 0;
        }
        node->kind = -1;
    }
}

/* 0x8006DED0
 * Remove one node from its tree and free it.  With recurse its children are
 * freed too; otherwise they take its place in the parent's child list (or
 * in the root list).  list is the root list; the (possibly new) root list is
 * returned. */
gaddr AtreeRemoveNode(gaddr node_addr, int32_t recurse, gaddr list)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    AtreeNode *node = GPTR(AtreeNode, node_addr);
    gaddr parent, prev, children;

    if (node_addr == 0)
        return list;
    if (recurse != 0)
        AtreeFreeNodes(node->child);
    parent = node->parent;
    if (parent != 0 && GPTR(AtreeNode, parent)->child == node_addr) {
        if (recurse == 0 && node->child != 0) {
            GPTR(AtreeNode, parent)->child = node->child;
            GPTR(AtreeNode, node->child)->parent = parent;
            children = node->child;
        } else {
            GPTR(AtreeNode, parent)->child = node->sibling;
            goto free_node;
        }
    } else if (node_addr == list) {
        if (recurse == 0 && node->child != 0) {
            GPTR(AtreeNode, node->child)->parent = 0;
            children = node->child;
            list = node->child;
        } else {
            list = node->sibling;
            goto free_node;
        }
    } else {
        prev = AtreeNodePrevSibling(node_addr, list);
        if (prev == 0)
            goto free_node;
        if (recurse == 0 && node->child != 0) {
            GPTR(AtreeNode, prev)->sibling = node->child;
            GPTR(AtreeNode, node->child)->parent = GPTR(AtreeNode, prev)->parent;
            children = node->child;
        } else {
            GPTR(AtreeNode, prev)->sibling = node->sibling;
            goto free_node;
        }
    }
    GPTR(AtreeNode, AtreeNodeLastSibling(children))->sibling = node->sibling;
free_node:
    if (node->mbnode != 0) {
        gdl_call_i4(FN_MB_REMOVE_NODE, node->mbnode, 0, 0, 0);
        node->mbnode = 0;
    }
    node->kind = -1;
    return list;
}

/* 0x8006E010
 * Move a node (with its subtree) below new_parent, as its last child.  The
 * MBNode follows when move_mbnode is set and the node has one.  A root node
 * is found in the root list `list`; the first node of that list cannot be
 * moved (the original writes through a null predecessor). */
void AtreeMoveNode(gaddr node_addr, gaddr new_parent, gaddr list, int32_t move_mbnode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    AtreeNode *node = GPTR(AtreeNode, node_addr);
    gaddr parent = node->parent;

    if (parent != 0 && parent == new_parent)
        return;
    if (parent != 0 && GPTR(AtreeNode, parent)->child == node_addr) {
        GPTR(AtreeNode, parent)->child = node->sibling;
    } else {
        gaddr prev = AtreeNodePrevSibling(node_addr, list);
        GPTR(AtreeNode, prev)->sibling = node->sibling;
    }
    node->sibling = 0;
    AtreeNodeLink(node_addr, new_parent, 0);
    if (move_mbnode != 0 && node->mbnode != 0)
        gdl_call_i4(FN_MB_NODE_REPARENT, node->mbnode, GPTR(AtreeNode, new_parent)->mbnode, 0, 0);
}

/* 0x8006E0BC
 * Free a whole tree: every root node with its subtree, then clear the
 * root pointer. */
void AtreeFreeTree(gaddr *root)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr list = *root, node = list;

    while (node != 0) {
        gaddr next = GPTR(AtreeNode, node)->sibling;
        list = AtreeRemoveNode(node, 1, list);
        node = next;
    }
    *root = 0;
}

/* AtreeNewNode through the bridge (six arguments: the definition and the model set are stack words). */
static gaddr atree_build_new_node(gaddr parent, gaddr root, gaddr name, gaddr bases, gaddr def, uint32_t model_set)
{
    gdl_guest_regs r = { { parent, root, name, bases } };

    r.stack[0] = def;
    r.stack[1] = model_set;
    r.stack_words = 2;
    gdl_guest_call(FN_ATREE_NEW_NODE, &r);
    return r.v0;
}

/* 0x8006D7A0
 * Build the animation tree of an entity from a tree set: the set's
 * sequence, key and object-swap tables go into the atree's animation state
 * (which is then reset), and one node is made for each node definition
 * below the node of its parent index.  A definition without a name makes a
 * group node; a named one is looked up first as prefix + name (when a prefix
 * is given and the model set has that object) and otherwise as set name +
 * name (both cut to 15 characters).  A node called "DUMMY" is hidden.  Every
 * node gets `flags`; the first definition without a parent is the root, a
 * later one is reported.  The node pointers are kept in a 0x200-entry array
 * on the stack, the name in the 16 bytes after it (more definitions are
 * reported as fatal and then run on over the name, as in the original).
 * The name is built with strncpy/strncat to 15 characters; a prefix or set
 * name of more than 15 characters makes the original's strncat run on over
 * the locals and saved registers after the name (no caller passes one).
 * Returns the root node. */
gaddr AtreeBuild(gaddr set_addr, gaddr atree_addr, gaddr prefix, uint32_t flags)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const AtreeSet *set = GPTR(AtreeSet, set_addr);
    const gaddr frame = gdl_guest_frame(0x860);
    const gaddr nodes = frame + 0x18;       /* gaddr[ATREE_MAX_NODES]: the node made for each definition */
    const gaddr name = frame + 0x818;       /* char[16]: the object name being looked up */
    const gaddr bases = atree_addr + 4;     /* the atree's AnimState: seqs, data, swaps */
    const uint32_t model_set = (uint32_t)(int32_t)set->model_set;
    gaddr root = 0;
    int32_t root_index = -1;
    int32_t i;

    /* the argument registers go to their home slots in the caller's frame; the original also keeps the root
     * index, the set name, the array and the definition offset in its frame (+0x828 .. +0x834) */
    GVAR(uint32_t, frame + 0x864) = atree_addr;
    GVAR(uint32_t, frame + 0x868) = prefix;
    GVAR(uint32_t, frame + 0x86C) = flags;
    GVAR(int32_t, frame + 0x828) = root_index;

    if (set->node_count > ATREE_MAX_NODES)
        gdl_call_i4(FN_FATAL_ERROR, STR_ATREE_TOO_MANY_DEFS, ATREE_MAX_NODES, (uint32_t)set->node_count, 0);
    GVAR(gaddr, atree_addr + 0x08) = set->data;
    GVAR(gaddr, atree_addr + 0x0C) = set->swaps;
    GVAR(gaddr, atree_addr + 0x04) = set->seqs;
    GVAR(uint16_t, atree_addr + 0x10) = set->seq_count;
    AnimStateReset(GPTR(AnimState, bases), 0);

    if (set->node_count > 0) {
        GVAR(gaddr, frame + 0x82C) = set_addr + 0x18;
        GVAR(gaddr, frame + 0x830) = nodes;
        GVAR(uint32_t, frame + 0x834) = 0;
    }
    for (i = 0; i < set->node_count; i++) {
        const gaddr def = set->node_defs + (uint32_t)i * 0x3C;
        const gaddr slot = nodes + 4u * (uint32_t)i;
        gaddr parent = 0;

        if (GVAR(int32_t, def + 0x38) >= i)
            gdl_call_i4(FN_FATAL_ERROR, STR_ATREE_PARENT_AFTER, (uint32_t)i, (uint32_t)GVAR(int32_t, def + 0x38), 0);
        if (GVAR(int32_t, def + 0x38) >= 0) {
            if (root == 0)
                gdl_call_i4(FN_FATAL_ERROR, STR_ATREE_PARENT_BEFORE_ROOT, (uint32_t)i, (uint32_t)GVAR(int32_t, def + 0x38), 0);
            /* the index is not range-checked: one at or after this definition reads a stale or foreign word */
            parent = gdl_guest_load32_checked(0x8006D8C0u,
                nodes + 4u * (uint32_t)GVAR(int32_t, def + 0x38));
        }
        GVAR(gaddr, slot) = 0;

        if (GVAR(int8_t, def) == 0) {
            /* unnamed definition: a group node */
            GVAR(char, name) = 0;
            GVAR(gaddr, slot) = atree_build_new_node(parent, root, name, bases, def, model_set);
        } else {
            if (prefix != 0) {
                gdl_guest_regs find = { { name, model_set, model_set, 0xFFFFFFFFu } };

                gdl_strncpy(GPTR(char, name), GPTR(char, prefix), 15);
                gdl_strncat(GPTR(char, name), GPTR(char, def), 15 - gdl_strlen(GPTR(char, prefix)));
                gdl_guest_call(FN_MBOX_FIND_OBJECT, &find);
                if ((int64_t)find.v0_64 >= 0)
                    GVAR(gaddr, slot) = atree_build_new_node(parent, root, name, bases, def, model_set);
            }
            if (GVAR(gaddr, slot) == 0) {
                gdl_strncpy(GPTR(char, name), set->name, 15);
                gdl_strncat(GPTR(char, name), GPTR(char, def), 15 - gdl_strlen(set->name));
                GVAR(gaddr, slot) = atree_build_new_node(parent, root, name, bases, def, model_set);
            }
            if (gdl_strcmp(GPTR(char, def), GPTR(char, STR_ATREE_DUMMY)) == 0)
                gdl_call_i4(FN_MB_NODE_SET_FLAGS, gdl_guest_load32_checked(0x8006D9C8u, GVAR(gaddr, slot)), 1, 0, 0);
            GVAR(char, name + 15) = 0;
        }

        if (GVAR(gaddr, slot) == 0)
            gdl_call_i4(FN_FATAL_ERROR, STR_ATREE_ADD_FAILED, (uint32_t)i, def, 0);
        /* a node that could not be made is read at address 0 */
        gdl_call_i4(FN_MB_NODE_SET_FLAGS, gdl_guest_load32_checked(0x8006DA20u, GVAR(gaddr, slot)), flags, 0, 0);
        if (parent == 0) {
            if (root == 0) {
                root_index = i;
                GVAR(int32_t, frame + 0x828) = root_index;
                root = GVAR(gaddr, slot);
            } else {
                gdl_call_i4(FN_DEBUG_PRINTF, STR_ATREE_MULTIPLE_ROOTS, name, (uint32_t)i, (uint32_t)root_index);
            }
        }
        GVAR(uint32_t, frame + 0x834) = (uint32_t)(i + 1) * 0x3C;
    }
    GVAR(int32_t, atree_addr + 0x3C) = set->node_count;
    GVAR(gaddr, atree_addr + 0x44) = set->node_defs;
    GVAR(gaddr, atree_addr + 0x40) = GVAR(gaddr, nodes);   /* the first entry; a stale stack word when there is no definition */
    if (root == 0)
        gdl_call_i4(FN_FATAL_ERROR, STR_ATREE_NO_ROOT, 0, 0, 0);
    gdl_guest_frame_release();
    return root;
}

/* 0x8006DC98
 * Find a tree set by name in an animation file: the sets follow the file
 * header at +0x10, 0x24 bytes each (name, then the offset of the set from
 * the file).  Returns the set's address, or 0 (reported when report is
 * set).  A null file is reported as fatal (and then read at address 0). */
gaddr AtreeMatch(gaddr file, gaddr name, int32_t report)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr entry = file + 0x10;
    int32_t i;

    if (file == 0)
        gdl_call_i4(FN_FATAL_ERROR, STR_ATREE_MATCH_NULL, name, 0, 0);
    for (i = 0; i < GPTR(int32_t, file)[0]; i++) {
        if (gdl_strcmp(GPTR(char, name), GPTR(char, entry)) == 0)
            return file + GPTR(uint32_t, entry)[8];
        entry += 0x24;
    }
    if (report != 0)
        gdl_call_i4(FN_DEBUG_PRINTF, STR_ATREE_NO_MATCH, name, 0, 0);
    return 0;
}

/* 0x8006DD4C
 * Build an animation tree from an animation file: the set called name (the
 * first set when name is null).  The tag is also copied (16 characters) to
 * the name of every atree slot that holds this file.  Returns what
 * AtreeBuild returns, 0 when the set is not found. */
gaddr AtreeBuildFromFile(gaddr file, gaddr name, uint32_t arg2, gaddr tag, uint32_t arg4)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gdl_guest_regs r = { { 0, arg2, tag, arg4 } };
    int32_t i;

    for (i = 0; i < GVAR(int32_t, G_ATREE_UNK_CF70); i++) {
        if (GPTR(gaddr, G_ATREE_SLOTS)[i] == file)
            gdl_strncpy(GPTR(char, G_ATREE_SLOT_NAMES + (uint32_t)i * 16u), GPTR(char, tag), 16);
    }
    if (name != 0) {
        gaddr set = AtreeMatch(file, name, 1);
        if (set == 0)
            return 0;
        r.a[0] = set;
    } else {
        r.a[0] = file + GPTR(uint32_t, file)[0x30 / 4];
    }
    gdl_guest_call(FN_ATREE_BUILD, &r);
    return r.v0;
}

/* 0x8006E9C4
 * After loading: resolve the object names of an object-swap table (offset
 * of the records from the table head in word 0, their number in word 1) to
 * object ids of the model set.  An empty name gives -1; a name that is not
 * found is reported and also gives -1. */
void AnimObjectSwapsResolve(gaddr table, uint32_t model_set)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr entry = table + GPTR(uint32_t, table)[0];
    int32_t i;

    for (i = 0; i < GPTR(int32_t, table)[1]; i++) {
        AnimObjectSwap *e = GPTR(AnimObjectSwap, entry);
        if (e->name[0] != 0) {
            int32_t id = (int32_t)gdl_call_i4(FN_MBOX_FIND_OBJECT, entry, model_set, model_set, 0xFFFFFFFFu);
            e->object = id;
            if (id == -1)
                gdl_call_i4(FN_DEBUG_PRINTF, STR_INIT_OANIM_LIST, entry, (uint32_t)i, 0);
        } else {
            e->object = -1;
        }
        entry += 0x28;
    }
}

/* 0x8006DB20
 * Make a loaded animation file usable and register it in an atree slot.
 * The offsets of the file header (sets +4, texture animations +0xC) and of
 * each tree set (sequences +0, texture animations +0xC, key data +4,
 * object swaps +8) become addresses; the object swaps are resolved against
 * the model set and the sequences' texture animations are tied to the
 * file's table; the set remembers the model set at +0x36.  A negative
 * `slot` takes the next free slot (more than 20 is reported as fatal and
 * the negative number is then used as it is).  Returns the slot. */
int32_t AtreeAlloc(gaddr file, uint32_t model_set, int32_t slot)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t *f = GPTR(uint32_t, file);
    int32_t i;

    if (f[1] != 0)
        f[1] = file + f[1];
    if (f[3] != 0)
        f[3] = file + f[3];
    for (i = 0; i < (int32_t)f[0]; i++) {
        gaddr set_addr = file + GPTR(uint32_t, f[1] + (uint32_t)i * 0x24u + 0x20u)[0];
        uint32_t *set = GPTR(uint32_t, set_addr);
        uint32_t keys = set[1];

        set[0] = set_addr + set[0];
        set[3] = set_addr + set[3];
        if (keys != 0)
            set[1] = AnimDataRelocate(set_addr + keys, 0);
        if (set[2] != 0)
            set[2] = set_addr + set[2];
        AnimObjectSwapsResolve(set[2], model_set);
        AnimSeqsResolveTexAnims(GPTR(AnimSeq, set[0]), (int32_t)set[5], f[3]);
        GPTR(uint16_t, set_addr + 0x36)[0] = (uint16_t)model_set;
    }
    if (slot < 0) {
        int32_t used = GVAR(int32_t, G_ATREE_UNK_CF70);

        if (used < 0x14) {
            slot = used;
            GVAR(int32_t, G_ATREE_UNK_CF70) = used + 1;
        } else {
            gdl_call_i4(FN_FATAL_ERROR, STR_TOO_MANY_ATREES, (uint32_t)used, 0, 0);
        }
    }
    GPTR(uint32_t, G_ATREE_SLOTS)[slot] = file;
    GPTR(uint8_t, G_ATREE_SLOT_NAMES)[slot * 0x10] = 0;
    GPTR(uint32_t, G_ATREE_SLOT_MODEL)[slot] = model_set;
    return slot;
}
