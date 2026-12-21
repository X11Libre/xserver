# Contribution Guidelines

1. All commits need a sign-off by the author (except for drafts)
   If additional reviewers gave their ack, a proper attribution
   header may be added.

2. Commit messages should explain what's really done here, and their
   headlines need a short and precise subject. See history for examples.

   Keep in mind that history is also a piece of documentation.

3. Once a release is out, bugfixes should be submitted separately, against
   the affected release branch(es) as well as master (so multiple pull requests)

4. If new functions or types are introduced, these should be documented
   in-code, so we can generate docs directly from the code :)

5. Use pull request tags if you can - if we need some more, just ask.

6. Pull requests that backport changes to a release branch must carry the `backport` label.
   Their title must start with the target branch name or release name in
   parentheses, for example `(release/25.5) ...` or `(25.5) ...`.

7. Pull requests that fix bugs must carry the `bug-fix` label. A bug-fix
   backport must carry both `bug-fix` and `backport`.
