## MODIFIED Requirements

### Requirement: An administrator can list Jackett's site definitions
The daemon SHALL let an administrator ask for the list of the site definition files in Jackett's repository, and SHALL ask only then: no request for it SHALL be made at start, by a job, on a schedule or by opening a page. The list SHALL be read at one commit of the repository and kept with that commit and the time it was read, in place of the list before. It SHALL show each file's name, whether a definition of that id is installed and whether the installed copy differs, and SHALL be searchable by name. Only a name of lower-case letters, digits and hyphens followed by `.yml` SHALL be taken; any other entry SHALL be left out and counted. When the folder's list from the contents API holds as many files as that API gives at most (1,000), the daemon SHALL read the folder again from the repository's git tree at the same commit and take only the files directly in the folder. A tree that the service says it cut, that does not say whether it is whole, or that cannot be read SHALL be refused with a sentence that says why, and the list before SHALL be kept; a part of a folder SHALL never be taken for the whole. When the service refuses for its rate limit, the page SHALL say so in a plain sentence and the list before SHALL be kept. The page SHALL name the licence Jackett is published under and link to it. Every action here SHALL be an administrator's, checked for the form's token.

#### Scenario: A folder at the limit
- **WHEN** the contents answer holds 1,000 files and the tree at the commit holds 1,200 files of the folder, files of other folders and a folder below it
- **THEN** the list holds the 1,200 files of the folder, none of the others, and is not marked as cut

#### Scenario: A tree that was cut
- **WHEN** the contents answer holds 1,000 files and the service says that the tree is truncated
- **THEN** the refresh is refused with a sentence that says the list could not be read whole, and the list before and every installed definition are unchanged
