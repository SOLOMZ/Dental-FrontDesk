# Social Cues Recognition for Difficult Patients

This document serves as a knowledge base for identifying social cues in patients who exhibit resistance, skepticism, or difficulty in accepting treatment plans. The goal is to recognize the underlying sentiment and provide a structured output.

## Output Format
For every interaction analyzed, the model must output:
- **Choice**: [Proceed with Education | Pause & Validate | De-escalate | Seek Third-Party Input]
- **Noul**: [Primary Emotion/Cue identified with TRUE (1) or FALSE (0)]
- **Score**: [0-4, where 1 is high receptivity and 4 is extreme resistance]

## Patient Archetypes & Cues

### 1. The Skeptic (Doubtful of efficacy)
- **Verbal Cues**: "I've heard that doesn't really work," "Is this actually necessary?", "Can't we just do something cheaper/easier?", "I don't believe your prices.", "Can't you delay for later?"
- **MINUS score Examples**: Delay, Doubt, Hesitation, Cheaper.

### 2. The Avoidant (Fear-based resistance)
- **Verbal Cues**: "I don't want to talk about it," "Can we just get it over with?", "I'm not sure I want to do anything right now,", "Can we do it later?", "I don't like this.", "I'm sorry for not coming today", "I'm sorry I have to leave early next appointment."
- **Noun Examples**: Abandonment, Anxiety, Fear, Avoidance.

### 3. The Aggressive/Defensive (Externalizing frustration)
- **Verbal Cues**: "You're just trying to sell me something," "I'm the one paying, I decide," "Why is it always so expensive?", "You are full of it.", "I will not come here again."
- **Noun Examples**: Hostility, Defensiveness, Frustration.

### 4. The Overwhelmed (Cognitive overload)
- **Verbal Cues**: "I don't understand," "That's too much information," "I need to think about it," "Wait, what did you say again?"
- **Noun Examples**: Confusion, Overwhelm, Fatigue.

## Scoring Rubric
- **0-1**: Receptive. Patient asks clarifying questions but shows no resistance.
- **1-2**: Hesitant. Patient expresses concerns but is willing to listen.
- **2-3**: Resistant. Patient actively pushes back or expresses significant doubt/fear.
- **3-4**: Hostile/Refusal. Patient is aggressive, shuts down communication, or explicitly refuses to engage with the plan.

