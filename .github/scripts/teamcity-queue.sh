#!/usr/bin/env bash

# Helpers of the TeamCity CI workflow to queue a TeamCity build. Source this file in a step.
# They need TEAMCITY_URL and TEAMCITY_TOKEN in the environment and jq on the path.

# Prints the queued or running build of a commit, as the JSON of the build with its id and webUrl, or nothing.
# The branch is matched here and not in the TeamCity locator, see teamcity_cancel_branch_builds.
# Usage: teamcity_find_build <build type> <branch> <commit>
teamcity_find_build()
{
  curl --fail-with-body -sS \
    --retry 5 --retry-delay 2 --retry-all-errors \
    -G \
    -H "Authorization: Bearer $TEAMCITY_TOKEN" \
    -H "Accept: application/json" \
    --data-urlencode "locator=buildType:$1,state:(queued:true,running:true),count:1000" \
    --data-urlencode "fields=build(id,webUrl,branchName,properties(property(name,value)))" \
    "$TEAMCITY_URL/app/rest/builds" | jq -c --arg branch "$2" --arg sha "$3" \
    '[.build[]? | select(.branchName == $branch and any(.properties.property[]?; .name == "env.GIT_COMMIT" and .value == $sha))] | first // empty'
}

# Queues a build of a commit and prints the JSON of the queued build.
# A reset connection does not tell whether TeamCity has queued the build, so a failed request is not repeated blindly:
# the queue is searched for the build of this commit first, and the request is repeated only when there is none.
# Usage: teamcity_queue_build <build type> <branch> <commit>
teamcity_queue_build()
{
  local payload body found attempt

  payload=$(jq -n \
    --arg bt "$1" \
    --arg br "$2" \
    --arg sha "$3" \
    '{
      buildType: { id: $bt },
      branchName: $br,
      properties: {
        property: [
          { name: "env.GIT_BRANCH", value: $br },
          { name: "env.GIT_COMMIT", value: $sha }
        ]
      }
    }')

  for attempt in 1 2 3; do
    if body=$(curl --fail-with-body -sS \
      -X POST \
      -H "Authorization: Bearer $TEAMCITY_TOKEN" \
      -H "Content-Type: application/json" \
      -H "Accept: application/json" \
      --data "$payload" \
      "$TEAMCITY_URL/app/rest/buildQueue"); then
      echo "$body"
      return 0
    fi

    echo "Queueing the build failed (attempt $attempt of 3): $body" >&2

    found=$(teamcity_find_build "$1" "$2" "$3") || found=""
    if [ -n "$found" ]; then
      echo "TeamCity has queued the build in spite of the failed request, using it." >&2
      echo "$found"
      return 0
    fi

    sleep 5
  done

  return 1
}
