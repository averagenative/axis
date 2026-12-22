## ADDED Requirements

### Requirement: The portal's lists are of the viewer's languages
The request portal SHALL read the Accept-Language header of a visit to its main page itself, with the reader that bounds and checks it (see the discover capability), and SHALL send the daemon, in the call `browse` only, the optional member `languages`: one to five codes of two or three lower-case letters, each once. It SHALL send no such member when the header gives no usable language or when the person chose every language, and SHALL send nothing else of the header, to any call. The daemon SHALL check the member again, refusing the whole body for a member that is not one to five such codes, as it refuses a member the operation does not define, and a body without it SHALL give the lists as before, unfiltered. The portal SHALL log and keep nothing of the header. The main page SHALL offer, under the list and when the header gave a language, the link "Show every language" (`language=all`), which its tabs and its paging links keep, and "Show only my languages" back; when the filter leaves a list empty it SHALL say so and offer "Show every language". Search and a title's page SHALL NOT be filtered.

#### Scenario: A usual browser
- **WHEN** a browser that sends `en-US,en;q=0.9,fr;q=0.8` opens the main page
- **THEN** the daemon is asked to browse with `"languages":["en","fr"]`, and the page offers "Show every language"

#### Scenario: Every language
- **WHEN** the person opens `/?language=all`
- **THEN** the daemon is asked to browse with no `languages` member, the tabs and the paging links carry `language=all`, and the page offers "Show only my languages"

#### Scenario: Hostile or no header
- **WHEN** the header is `*`, holds only weights of 0, is longer than 512 bytes or is missing
- **THEN** the call has no `languages` member and the page offers no link

#### Scenario: Never more than five
- **WHEN** the header lists eight languages, one of them twice
- **THEN** the call carries five codes, in order, each once

#### Scenario: The daemon refuses what the portal would not send
- **WHEN** a body of `browse` has `languages` that is empty, is not an array, has six codes, a code of capital letters or of four letters, or a code twice
- **THEN** the daemon answers 422 and no list is read

#### Scenario: A portal of before
- **WHEN** a portal that sends no `languages` browses
- **THEN** the daemon answers the list unfiltered

#### Scenario: Nothing is logged
- **WHEN** a browser sends a header with a distinctive tag
- **THEN** no log line and no call to the daemon holds it, and no call but `browse` carries a language

#### Scenario: Nothing left
- **WHEN** the filter leaves a list empty
- **THEN** the page says that the list holds no title in the languages the browser asks for, and links "Show every language"
