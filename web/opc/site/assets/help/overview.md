# Overview

OPC Hub is the web front end of the Jde OPC services.

It lets you:

- browse and secure the OPC UA servers the gateways connect to
- manage who may do what
- watch the services that make it up

## Sections

- [Gateways](/gateways) - the gateways, their server connections and the node trees behind them.
  See [Gateways help](/help/gateways).
- [Access](/access) - users, groups, roles, resources and the permissions that tie them together.
  See [Access help](/help/access).
- [Applications](/apps) - the running services, their logs and their log levels. See [Applications help](/help/apps).

## First steps

### The bundled OPC server

1. Sign in with Google, using the account button at the right of the top bar.
2. There is nothing to add. The installer's OPC UA Server component set up the **OpcServer** connection.
   It is listed as *Jde OpcServer* at `opc.tcp://127.0.0.1:4840`. Your sign-in reaches it.

### An OPC UA server of your own

1. Under [Applications](/apps), open the **OpcHub** card (**Gateway** when the gateway runs on its own), press **Add**
   on its **Connections** tab, fill these in and save:
   - **Slug** - the short name that stands for the connection in URLs and at sign-in, `plant1` say.
     It is fixed once saved.
   - **Name** - what the pages call the connection.
   - **Description** - optional, your own note of what the server is.
   - **Kind** - leave it at **OPC UA**, the default. **Open Protocol** is for a tightening controller, as
     [Instances](/help/gateways#instances) describes.
   - **URL** - the server's endpoint, `opc.tcp://plant-server:4840` say.
   - **Certificate URI** - empty for an unsecured session, or set as [Security](/help/gateways#security) describes.
   - **Default Namespace** - the namespace index a node address uses when it names none.
     Node URLs carry an index only where it differs from this one (`4~Examples`), which keeps the common case readable.
     Set it to the index your server keeps its own nodes under. Its documentation or its address space will say.
     A wrong value is not refused here. It shows up later as node addresses that will not resolve.

   With a URL entered, **Discover** lists what the server offers.
   Choosing an endpoint fills in the URL, Certificate URI, Security Mode and Security Policy.
   **Test Connection** checks the form before you save.
   The fields below Default Namespace can stay empty.
   They are under [Connection settings](/help/gateways#connection-settings).
2. Have the hub and the server trust each other's certificates, as [Security](/help/gateways#security) describes.
3. Sign in as one of that server's users, on the [login page](/login):
   - **Username** - the connection's slug from step 1, a backslash and the user's name on the server:
     `plant1\operator1`.
     The slug prefix is what picks the connection, so give it.
     Without a prefix the hub uses its default connection. That is the bundled server, when that component is installed.
     With no default connection the sign-in is refused with *"No default OPC server connection."*
     The bundled server is a connection like any other. Its slug is `OpcServer`.
   - **Password** - that user's password on the server.

   Adding the connection is what created this login: the hub makes a sign-in provider for the slug as the connection
   saves, and your first sign-in creates your user.

### Then

1. Open [Gateways](/gateways), pick the gateway, then the server connection, and browse the node tree.
2. Under [Access](/access), put users into groups and grant the groups roles.
   The installer seeds these roles to start from:
   - Viewer
   - Operator
   - Maintenance Technician
   - Engineer
   - System Administrator
   - Owner

   The list also holds **Gateway Instance** and, with the OPC UA Server component, **OPC Server Instance**.
   They are for the services' own accounts, not for people.
3. Only then turn on a resource's **Enforced** switch, on the [Resources](/access/resources) list.
   [Access help](/help/access#resources) says what that changes.

## Getting around

The [home page](/) has a tile for each section, [Help](/help) among them, and a row of the pages you visited recently.

The rail down the left edge opens each section from any page. Help is not on it.

[Navigation](/help/navigation) describes:

- the rail
- search
- favorites
- breadcrumbs
- themes
- signing in

The `?` button in the top bar opens the help topic for whichever page you are on.

## Services

| Service | Process | Role |
|---|---|---|
| OPC Hub | `Jde.Opc.Hub` | signs users in, holds the access database, collects the services' logs, connects to OPC UA servers and serves their nodes to this site |
| OPC server | `Jde.Opc.Server` | an OPC UA server of its own, fed by a PLC or by the emulator |

The hub is two services in one process. That is how the installer sets them up.

They can also run apart:

- the **application server** (`Jde.App.Server`) signs users in, holds the access database and collects logs
- separate **OPC gateways** (`Jde.Opc.Gateway`) each hold the connections to their own OPC UA servers,
  and can be set up for individual locations

The pages are the same either way.