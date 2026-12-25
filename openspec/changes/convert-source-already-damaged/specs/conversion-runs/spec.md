## MODIFIED Requirements

### Requirement: Failures and refusals in a row pause the run
A running run SHALL pause itself, saying why and naming the last file, when as many files in a row as `convert.run_failures` (default 3) were rejected by a check of the converted file or failed, and when twenty files in a row were refused when it asked for them. A file done SHALL start both counts again, and so SHALL a person's resume; a file converted with a copied track damaged in the original (A copied track damaged in the original, conversion-execution) is a file done. A file skipped for its own matter (not worth it, changed, a gate before placement) SHALL NOT count as a failure.

#### Scenario: Failures in a row pause the run
- **WHEN** three files in a row fail or are rejected by checks of the converted files, after one not worth it and one done
- **THEN** the run pauses after the third, saying "3 files in a row failed or were rejected", the one not worth it skipped with its reason

#### Scenario: Refusals in a row pause the run
- **WHEN** every file of a list is refused when asked for
- **THEN** the run pauses after twenty, the rest of the list still waiting

#### Scenario: Damaged in the original, three in a row
- **WHEN** three files in a row are converted, each passing check 5 with a copied track damaged in the original
- **THEN** the run does not pause, its counts in a row are 0, and it asks for the next file

## ADDED Requirements

### Requirement: Files converted with a track damaged in the original are listed
A file of a run whose conversion passed check 5 with a copied track damaged in the original SHALL be settled done with the reason code `damaged_in_original` and the conversion's note as its reason text. The run's page SHALL show such files apart from the skips, in a card **Converted with a track already damaged in the original** that says what it means, how many there are and their size, with a link to their list; the list SHALL show each file with its note and a link to its conversion, and no button to convert it anyway. The files finished last SHALL show the note beside the file, and the API's `reason` of a run's file SHALL carry it.

#### Scenario: Listed apart
- **WHEN** a run converted a file with a track damaged in the original, and skipped none
- **THEN** its page has the card with "1 file" and a link to the list, no card of skips, and the list shows the note and the conversion
