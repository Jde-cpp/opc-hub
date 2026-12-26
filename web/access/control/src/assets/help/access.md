# Access

The [Access](/access) section is where users are given rights.

A right comes from a **permission**: an allow or a deny of one action on one **resource**.

Permissions are collected into **roles**. Roles are granted to **groups** and to **users**.

These pages grant rights through roles only. A permission is never written straight onto a user or a group.

A deny always wins. What a user ends up with on a resource is everything the user's roles allow, less anything any of them denies.

The section opens on a card for each list: **Users**, **Groups**, **Roles** and **Resources**.

## Lists

The four lists work as every list on the site does - **Add**, the views, the **Deleted** view - and so do the pages their rows open: see [Lists and records](/help/lists).

Two lists have no **Add**:

- [Users](/access/users) come into being by signing in. A Google or OPC server account is added the first time it signs in, and a certificate identity when the app server enrolls it.
- [Resources](/access/resources) are registered by the services themselves.

The resources list is the one with no **Deleted** view, as [Lists and records](/help/lists#columns) says. A resource row opens a read-only page of who holds rights on it. See [Resources](#resources).

Users, groups and roles are deleted and restored as any record is. A deleted group or role also offers **Purge**, which removes it for good.

## Users

A user's page has four tabs: **Properties**, the **Groups** the user belongs to, the **Roles** granted to the user directly, and **Effective rights**.

**Properties** describes the account. A user that signs in with a certificate also gets two sections: **Public key**, with the key and its modulus, and **Certificate**, with the subject, issuer, fingerprint, subject alternative names and expiry. The modulus, subject, issuer and fingerprint each have a copy button.

Past the expiry, the sign-in is refused until the client presents a renewed certificate that the server trusts. The section then shows the new one.

The provider and the login name are fixed once the user exists.

**Effective rights** is what the user can actually do on each resource through every group and role. It is the same answer the server enforces.

A tick is an allowed right and a red mark a denied one. Hover either to read the grants behind it:

- a role;
- a role via a group;
- a direct grant, which these pages do not create but the server may still hold.

The **Enforced** column says whether the resource is checked at all.

A deleted user is refused everything. The tab says so and lists no rights until the user is restored.

A resource that is enforced and that the user holds no grant on is a lockout: every right it offers is marked, and the mark says so. That is the row to look for after turning **Enforced** on.

Rights granted on individual OPC nodes are folded under the row of the resource they belong to. Expand it to see them. Each is named, and links to its node page where the node can be resolved.

A node is enforced from the moment any role is granted on it. Under it, the OPC server adds the node's grants to what the user holds on the table above it, and a deny on either wins. A grant on a node never takes away what the table gives, whether or not the table is enforced.

So a node's row shows the table's grants as well as its own; hover a mark to see which. A node configured inside another also gets that node's grants, which its row does not show.

A user who holds nothing on the node or on its table is locked out of that part of the tree, and the node's row shows the lockout.

When the list has no row for the node's table (the table is not enforced and the user holds no grant on it), the node row stands on its own in the list instead of under the table.

Opening a user's page needs **Read** on `users` and on `acl`, your own page included. The **Effective rights** tab also needs **Read** on `resources` while that is enforced.

## Groups

A group's page has **Properties**, its **Users**, the child **Groups** nested in it, the **Roles** granted to it, and **Effective rights**. A user in a group holds everything that group's roles carry, and everything carried by the groups it is nested in.

**Effective rights** is what a member gets through the group. That is its own grants and those of the groups it is nested in, not its child groups'.

It reads as a user's does. Hover a mark to read the grants behind it: a role, a role via a parent group, or a direct grant.

Only resources the group gives something on are listed. One it gives nothing on is not a lockout, since a member may hold it elsewhere.

A deleted group passes nothing on. Neither does a grant that reaches it through a deleted parent group or a deleted role.

Reading the tab needs what reading another user's does, under [Users](#users).

## Roles

A role's page has **Properties**, the **Permissions** it carries, the child **Roles** it includes, and the **Groups** and **Users** it is granted to. A role hands on everything its child roles carry.

Unchecking a child role cuts that one link. The child role itself, its permissions and its other memberships are left alone.

### The Permissions grid

One row per resource, one column per right, and a cell is clicked through three states:

1. blank - the role says nothing about that right
2. ticked - the role **allows** it
3. a red mark - the role **denies** it

Clicking a red mark returns the cell to blank. **All** runs a whole row through the same three states at once, and **None** clears everything the row allows. A right the resource does not offer has no cell at all. The read-only **Deleted** column is the resource's enforcement state: ticked means the resource is not enforced.

## Rights

| Right | On a record type | On an OPC node |
|---|---|---|
| **Create** | add a record | |
| **Read** | see records | read the value and its history |
| **Update** | change a record | write the value and its history |
| **Delete** | mark a record deleted | write history |
| **Purge** | remove a deleted record for good | |
| **Administer** | grant and revoke permissions on that resource | write the node's status, timestamp and access attributes |

**Subscribe** and **Execute** belong to the same vocabulary and appear only on the resources that declare them.

Most record types offer the six above, but not all:

- users add **Execute** and **Subscribe**;
- roles add **Subscribe**;
- the resources table offers only **Read**, **Delete**, **Administer** and **Subscribe**;
- the `acl` table offers only **Read**, **Administer** and **Subscribe**.

## Resources

A resource is what a permission names. When a service starts it registers one for each table that offers rights, plus any it declares by name. Internal tables with no rights, such as `identities` and `providers`, get none.

Granting a role on an OPC node mints a resource scoped to that node.

The [Resources](/access/resources) list is the registered ones, a row each, with an **Enforced** toggle.

Node-scoped resources and a historian group's are not listed here. They are granted from the node's own page and from the group's **Access** tab. See [Gateways](/help/gateways) and [Historian groups](/help/gateways/groups#access). They appear under a user's **Effective rights**.

A new installation enforces nothing. While a resource is unenforced the hub checks nothing on it, and everyone, signed in or not, has full access to it. The OPC server still applies its own limits on what the signed-in user may read and write.

One exception: the bundled OPC server refuses history edits and deletes on its nodes until a node resource is enforced.

Once a resource is enforced, only a user holding a grant gets through. That includes you.

So grant first and enforce second. Enforcing a resource you hold no permission on shuts you out of it as surely as anyone else.

That is why the **Enforced** toggle asks before it changes either way.

A page whose table you may not read does not open. If you have not signed in, the sign-in page opens in its place and takes you on to the page once you have.

If you have signed in, or the site offers no sign-in, a **No access** page names the resources the page takes **Read** on. Its **Try again** reads your rights afresh, so it opens the page as soon as an administrator has granted them.

A page that gathers several tables in tabs or tiles, such as a gateway's, still opens, and says each table's refusal in place.

Granting on an enforced resource takes **Administer** on it. So do editing the resource and a service's claim to answer for its grants.

Once the resources table is itself enforced, **Delete** on that table counts as **Administer** on every resource. The **Enforced** toggle takes that **Delete**. Whoever may stop enforcing a resource may administer it as it stands, rather than open it to everyone to do so.

A denied **Administer** on the resource still refuses.

### A resource's page

Clicking a row opens the resource's own page, which answers who can reach it. It says whether the resource is enforced, and has three tabs:

- **Roles** - each role holding a permission on it, itself or through a child role.
- **Groups** - each group a grant reaches: a role or a permission granted to it, or to a group it is nested in.
- **Users** - each user a grant reaches, directly or through a group, with the rights the server enforces for them.

A tick is an allowed right and a red mark a denied one. Each right the resource offers has a column, as does any other a listed grant holds. Hover a mark to read the grants behind it, as on a user's **Effective rights**. Each name links to its own page.

A user not on the **Users** tab holds nothing on the resource: denied while it is enforced, unchecked while it is not. Reading the page needs what reading another user's **Effective rights** does, under [Users](#users).

The page is the resource's own row. Rights granted on its individual OPC nodes are on each node's page.

### What the hub gates, and what it does not

The hub gates **its own** resources:

- the tables behind these pages;
- the server connection list, both reading it and opening a session on one of its connections.

Logs have one resource per application: `app/logs` for the hub, `opc.install/logs` for the bundled OPC server.

- **Read** shows that application's log and its log settings.
- **Update** changes its log settings and the levels the hub stores for it.

Like every resource, these ship unenforced. Until you enforce one, anyone can read that application's log and read and change its log settings, even without signing in. The hub's log also holds the lines the OPC server sends it, and those need Read on the server's `logs` as well.

Web sessions have one resource, `app/sessions`, for every instance's **Web Sessions** tab.

- **Read** lists them.
- **Administer** ends someone else's. Nothing on these pages does that.

Signing out needs no grant. A user may end their own session, and a stand-alone gateway may end the sessions it signed users in to.

The registered services have one resource, `app/instances`. Every user may read which services are registered, by program and instance name, which the pages find a service by. **Read** on `app/instances` shows the rest: each service's host, process id, start and memory, as the [Applications](/apps) page lists them, and when its earlier runs ended.

Registering a service has its own resource, `app/registration`. A service registers when it connects to the hub, and **Create** on `app/registration` lets it.

- A registered service can sign users in to the hub, so only the services' own accounts should hold it: the shipped **OPC Server Instance** and **Gateway Instance** roles do.
- Enforce it once those accounts have their roles. Until then, any signed-in user could register a service, then sign in as anyone.

The gateway also has three resources with no table behind them:

- `gateway/sessions` gates the gateway's OPC sessions.
- `gateway/search` gates the navbar's node search.
- `gateway/endpoint` gates the gateway's own OPC UA endpoint, its **Endpoint** tab and where a group's page says its members are served.

The hub also gates the nodes of the **bundled** Jde OPC server, which enforces them itself. Delegation only lets that server answer who may grant rights on its nodes.

The hub does **not** gate the nodes of a third-party OPC server. You sign in to such a server as one of *its* users (`slug\user`), the hub opens the session as that user, and what you may then read or write is that server's own decision, taken in its own configuration tool. No role here grants or withholds it, and the node page's **Permissions** tab is not offered for one.

So a role's rights on an OPC node - the right-hand column above - describe the bundled server. Against a server of your own, a role still decides what a user may do *in the hub*; the values themselves are the server's to protect.