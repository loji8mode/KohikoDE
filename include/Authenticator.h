#pragma once

#include <string>

namespace Kohiko
{

// Thin wrapper around libpam for LockScreen's password check - see
// LockScreen.cpp for the one place this gets called, and this
// project's `pam/kohiko` file, which needs to be installed as
// `/etc/pam.d/kohiko` (see the README's Building section) for
// well-defined behavior. Without it, PAM falls through to
// `/etc/pam.d/other`, whose contents vary by distro: Arch/Fedora/RHEL
// ship a strict deny-everything `other`, while Debian/Ubuntu's
// default `other` just includes the same common-auth stack a real
// account password would already pass - so a missing service file
// fails *closed* on some distros and fails *open* (silently
// authenticates against the ordinary login stack) on others. Install
// the file; don't rely on either fallback.
//
// Authenticate() runs the actual PAM conversation in a short-lived
// forked child rather than directly in this (fairly complex, several
// threads and X11 connections deep) process - pam_unix itself already
// forks its own small unix_chkpwd helper internally to check the
// password without needing raw read access to /etc/shadow, and in
// practice that inner fork() can interact badly with whatever else a
// large process happens to be doing at that exact moment (this was
// found - and reliably reproduced - while testing this class: with
// this process's SIGCHLD handling and threads left in place,
// pam_authenticate() could hang indefinitely; in a fresh, single-
// purpose child with nothing else going on, it works exactly as it
// should every time). Giving the whole PAM call the same kind of
// clean, minimal child process unix_chkpwd itself gets sidesteps the
// question entirely rather than needing to fully diagnose it.
class Authenticator
{
public:

    // Why an authentication call is being performed. Only the automatic
    // startup/lock passwordless-account probe may skip PAM_FAIL_DELAY;
    // interactive submissions always preserve unmodified PAM delay rules,
    // including when the user submits an empty password field.
    enum class AuthPurpose
    {
        Interactive,
        PasswordlessProbe,
    };

    // Pure policy helper used by both AuthenticateInChildProcess() and unit tests.
    static bool ShouldBypassFailDelay(AuthPurpose purpose, const std::string& password);

    // Synchronous - blocks for as long as the fork/PAM conversation/
    // wait takes (typically near-instant for pam_unix). Returns true
    // only on a genuine successful authentication *and* a passing
    // account check (pam_acct_mgmt - catches an expired or locked
    // account even if the password itself was right).
    //
    // Strictly for interactive user-submitted authentication.
    // Never bypasses PAM_FAIL_DELAY, even if `password` is empty.
    static bool Authenticate(
        const std::string& username,
        const std::string& password
    );

    // Automatic probe used by LockScreen::Lock() while the opaque lock
    // cover and grabs are held to detect passwordless accounts without
    // incurring PAM's default fail-delay on normal passworded accounts.
    static bool ProbePasswordless(const std::string& username);

private:

    // The actual pam_start/pam_authenticate/pam_acct_mgmt/pam_end
    // sequence - always run inside the child process Authenticate()/
    // ProbePasswordless() forks, never directly in the caller's own process.
    static bool AuthenticateInChildProcess(
        const std::string& username,
        const std::string& password,
        AuthPurpose purpose
    );

    static bool RunInFork(
        const std::string& username,
        const std::string& password,
        AuthPurpose purpose
    );

};

}
