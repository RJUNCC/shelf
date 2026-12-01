// Signing in to OneDrive with a Microsoft account (MSAL, loaded as
// window.msal). Shelf's app registration is a public one: the client id
// isn't a secret, and nothing but OneDrive files is asked for.
//
// This page is also MSAL's "redirect bridge": Microsoft sends the user back
// here with the answer in the address, and the bridge hands it to the page
// that asked (or, for a hidden token refresh, to the frame that asked).

export const CLIENT_ID = '38e962ae-f1cb-4375-9d85-60dcc3509579'
const SCOPES = ['Files.ReadWrite']

let app = null
let account = null

const hasAuthResponse = () => /[#&?](code|error)=/.test(location.hash + location.search) && /state=/.test(location.hash + location.search)

// Returns 'bridged' when this load only passed an answer on (the page is
// about to go elsewhere), else the signed-in account or null.
export async function start() {
    if (hasAuthResponse()) {
        await window.msalRedirectBridge.broadcastResponseToMainFrame()
        return 'bridged'
    }
    app = new window.msal.PublicClientApplication({
        auth: {
            clientId: CLIENT_ID,
            authority: 'https://login.microsoftonline.com/consumers',
            redirectUri: location.origin + location.pathname,
        },
        cache: { cacheLocation: 'localStorage' },
    })
    await app.initialize()
    const result = await app.handleRedirectPromise()
    account = result?.account ?? app.getAllAccounts()[0] ?? null
    if (account) app.setActiveAccount(account)
    return account
}

export function signedIn() { return account }

export function signIn() { return app.loginRedirect({ scopes: SCOPES, prompt: 'select_account' }) }

export async function signOut() {
    const was = account
    account = null
    await app.logoutRedirect({ account: was, postLogoutRedirectUri: location.origin + location.pathname })
}

// A token for Microsoft Graph. When Microsoft wants the user again (a
// sign-in a day old with Safari's cookie rules), it goes there and back;
// usually that takes no typing.
export async function token() {
    if (!account) throw new Error('Not signed in')
    try {
        return (await app.acquireTokenSilent({ scopes: SCOPES, account })).accessToken
    } catch (error) {
        if (error instanceof window.msal.InteractionRequiredAuthError
            || /interaction_required|login_required|consent_required|no_tokens_found|refresh_token_expired/i.test(error?.errorCode ?? '')) {
            if (navigator.onLine) await app.acquireTokenRedirect({ scopes: SCOPES, account })
        }
        throw error
    }
}
