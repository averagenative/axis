## ADDED Requirements

### Requirement: A format profile with no languages follows the installation
A book format profile whose list of languages is empty SHALL take the installation's wanted languages wherever its languages are read: the search's judgement of a release, the import's check of the language a file gives, the weighing of an author's works and a request's other languages. With no language wanted it SHALL take any language, as before. The Format profiles page SHALL say which: the profile's own languages, "Follows Region and language" with the languages, or "Any".

#### Scenario: English wanted
- **WHEN** the wanted languages are English and a release of a book under a built-in profile names its language as German
- **THEN** the release is rejected as a language the profile does not take

#### Scenario: No language wanted
- **WHEN** no language is wanted
- **THEN** that release is not rejected for its language, and the Format profiles page says "Any"
