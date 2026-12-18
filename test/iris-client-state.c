/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <stdbool.h>

#include "dix/dix_priv.h"
#include "include/dixstruct.h"
#include "include/privates.h"
#include "include/resource.h"
#include "scrnintstr.h"
#include "Xext/iris/iris_priv.h"
#include "Xext/xfixes/xfixesint.h"
#include "tests-common.h"

static ClientPtr iris_client_state_test_client;
static ClientState iris_client_state_test_states[2];
static unsigned int iris_client_state_test_count;
static bool iris_client_state_test_skip_close_connection;

void __real_CloseDownConnection(ClientPtr client);
void __wrap_CloseDownConnection(ClientPtr client);

void __wrap_CloseDownConnection(ClientPtr client)
{
    if (iris_client_state_test_skip_close_connection) {
        return;
    }

    __real_CloseDownConnection(client);
}

static void
iris_client_state_test_record(CallbackListPtr *pcbl, void *closure, void *data)
{
    NewClientInfoRec *clientinfo = data;

    (void) pcbl;
    (void) closure;

    if (clientinfo->client != iris_client_state_test_client) {
        return;
    }

    assert(iris_client_state_test_count < ARRAY_SIZE(iris_client_state_test_states));
    iris_client_state_test_states[iris_client_state_test_count++] =
        clientinfo->client->clientState;
}

static void
test_iris_context_destroyed_on_retained_then_gone(void)
{
    static ClientRec server_client;
    static ScreenRec screen;
    ClientPtr client;
    IrisContextPtr context;
    XID context_id;

    dixResetPrivates();
    assert(IrisPrivateInit());
    assert(XFixesClientDisconnectInit());

    serverClient = &server_client;
    clients[0] = serverClient;
    currentMaxClients = 1;
    InitClient(serverClient, 0, NULL);
    assert(InitClientResources(serverClient));
    assert(IrisInit());

    client = dixAllocateObjectWithPrivates(ClientRec, PRIVATE_CLIENT);
    assert(client);
    InitClient(client, 1, NULL);
    assert(InitClientResources(client));
    client->closeDownMode = RetainPermanent;
    clients[1] = client;
    currentMaxClients = 2;

    iris_client_state_test_client = client;
    iris_client_state_test_count = 0;
    assert(AddCallback(&ClientStateCallback, iris_client_state_test_record, NULL));

    context_id = client->clientAsMask | 1;
    context = IrisContextCreate(client, context_id, &screen);
    assert(context);
    assert(IrisContextLookup(client, context_id) == context);

    iris_client_state_test_skip_close_connection = true;
    CloseDownClient(client);
    iris_client_state_test_skip_close_connection = false;
    assert(client->clientGone);
    assert(client->clientState == ClientStateRetained);
    assert(iris_client_state_test_count == 1);
    assert(iris_client_state_test_states[0] == ClientStateRetained);
    assert(!IrisContextLookup(client, context_id));

    CloseDownClient(client);
    assert(iris_client_state_test_count == 2);
    assert(iris_client_state_test_states[1] == ClientStateGone);
    assert(clients[1] == NULL);
    assert(currentMaxClients == 1);
}

const testfunc_t *
iris_client_state_test(void)
{
    static const testfunc_t testfuncs[] = {
        test_iris_context_destroyed_on_retained_then_gone,
        NULL,
    };

    return testfuncs;
}
