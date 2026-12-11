# Signing FrontLinkSetup.exe

An unsigned installer gets SmartScreen and antivirus warnings. [SignPath Foundation](https://signpath.org) signs
open-source projects for free, and the release workflow is ready for it. These steps need the repository owner; nothing
here can be done for you.

## What is already in place

* The licence is 0BSD (OSI-approved). Every file in the release is built from this repository.
* `.github/workflows/release.yml` builds the installer, hands it to SignPath, waits up to 4 hours for the signing
  request to be approved, checks the signature and publishes the signed file. This happens only for a new release; an
  ordinary push asks nothing. Without the settings below the release is published unsigned, as now.
* `.signpath/artifact-configuration.xml` is what to sign: `FrontLinkSetup.exe`, whose product name must be FrontLink
  and whose product version must be the version being released.
* The README has the "Code signing policy" and "Privacy" sections the foundation asks for. FrontLinkSetup shows the
  privacy note in its window.

## Steps

1. Turn on two-factor sign-in on GitHub (the foundation requires it of everyone in the project).
2. Apply at [signpath.org](https://signpath.org) (Apply / "Get started"), naming `https://github.com/caseblau/FrontLink`.
   The foundation checks the project's reputation by hand; answer their questions there.
3. Once accepted, in SignPath:
   * set up two-factor sign-in for the SignPath account;
   * in the project (slug `FrontLink`), paste `.signpath/artifact-configuration.xml` into its artifact configuration;
   * use the signing policy the foundation sets up (normally `release-signing`) and add GitHub as its trusted build system;
   * make an API token for a CI user that may submit to that policy.
4. In the GitHub repository, under Settings, then Secrets and variables, then Actions:
   * secret `SIGNPATH_API_TOKEN`: the token;
   * variable `SIGNPATH_ORGANIZATION_ID`: the organization's id (in SignPath's URL and settings);
   * only if they differ from `FrontLink` / `release-signing`: variables `SIGNPATH_PROJECT_SLUG`, `SIGNPATH_POLICY_SLUG`.
5. In README.md's "Code signing policy", replace the first paragraph with:
   `Free code signing provided by [SignPath.io](https://signpath.io), certificate by [SignPath Foundation](https://signpath.org).`
6. Release a new version. The workflow waits on the signing request: approve it in SignPath (each release needs it).
   The run's log shows `signature: Valid, CN=SignPath Foundation, ...`.

If the signing step fails, the release is not published. Then either fix the setup and re-run the workflow, or remove
the secret to publish unsigned.